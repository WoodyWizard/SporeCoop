#!/usr/bin/env python3
"""4-Agent DeepSeek Autonomous Playtest Runner for SporeCoop.

Spawns 2..4 parallel AI player agents (DeepSeek Chat / Reasoner or any OpenAI-compatible
endpoint) with distinct human-like personas (Leader, Diplomat, Aggressor, Chaos QA)
playing SporeCoop simultaneously through the SporeCoop MCP tools, plus a background
Oracle thread watching all instances for crashes, faults, hangs, and stuck pauses.

Writes a complete Markdown report with screenshots, logs, and repro steps to:
  out/ai-playtest/<timestamp>/report.md

Zero external pip dependencies (Python 3 stdlib only).

Usage:
  export DEEPSEEK_API_KEY="sk-..."

  # Deep gameplay test on Civ Rivals (15 min, OpenCode Go DeepSeek):
  LAB_LANE=2 python3 tools/ai_playtest.py --backend opencode --focus gameplay --players 4 --fixture civ_npc --mode rivals --minutes 15

  # Overnight 6-hour autonomous marathon from Cell (or Tribe/Civ) with live report checkpoints:
  LAB_LANE=2 python3 tools/ai_playtest.py --backend opencode --focus gameplay --players 4 --fixture cell --mode rivals --minutes 360 --round-timeout 150

  # Connect to an already-running MCP HTTP server:
  python3 tools/ai_playtest.py --mcp-url http://127.0.0.1:8765/mcp --minutes 10

  # Offline dry-run with mock LLM (verifies full 4-agent pipeline with zero API calls):
  python3 tools/ai_playtest.py --mock --players 4 --steps 4
"""
import argparse
import datetime
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import log_audit  # noqa: E402
import spore_mcp  # noqa: E402
import visual_audit  # noqa: E402

# Default OpenCode Go DeepSeek models per role:
# deepseek-v4.1-flash (1017) is faster (~175 tok/s), natively multimodal (can inspect its own screenshots),
# and matches or beats v4-pro on agentic benchmarks.
OPENCODE_MODELS = {
    'host': 'opencode-go/deepseek-v4.1-flash',
    'guest1': 'opencode-go/deepseek-v4.1-flash',
    'guest2': 'opencode-go/deepseek-v4.1-flash',
    'guest3': 'opencode-go/deepseek-v4.1-flash',
}

PERSONAS = {
    'host': {
        'title': 'Host / Normal Leader',
        'goal': (
            'Play normally as the session host: open F9 to inspect race progress and relations, '
            'build up your tribe/city/empire, interact with NPCs, test alliances or wars, '
            'and verify that stage goals and UI controls respond cleanly.'
        ),
    },
    'guest1': {
        'title': 'Guest 1 / Diplomat & Social Tester',
        'goal': (
            'Play as a peaceful/social guest: in Tribe try buying musical instruments and befriending NPCs; '
            'in Civ open F9 -> Rivals to test choosing your starting specialty (Military/Religious/Economic) '
            'and sending diplomatic gifts/alliances; in Creature try socializing; verify progress bars update.'
        ),
    },
    'guest2': {
        'title': 'Guest 2 / Aggressor & Combat Tester',
        'goal': (
            'Play as an aggressive rival guest: open F9 -> Rivals to declare war or buy Influence, '
            'select units/vehicles, attack NPCs or rival targets, try capturing huts/cities, '
            'and test combat tools/superweapons.'
        ),
    },
    'guest3': {
        'title': 'Guest 3 / Chaos QA Tester',
        'goal': (
            'Act like an unpredictable human tester: open and close F9 pages, toggle buttons, '
            'try opening planners/editors and selling or modifying buildings, test pan_camera + screen clicks, '
            'occasionally reconnect_player to test rejoin persistence, and verify nothing crashes or locks up.'
        ),
    },
}

GAMEPLAY_PERSONAS = {
    'host': {
        'title': 'Host / Strategic Progression Leader',
        'goal': (
            'Drive real stage progression like a dedicated human player: gather resources, build structures/units, '
            'ally or conquer NPCs, enter editors to upgrade your creature/vehicle/city, and push toward stage victory '
            'and the next stage transition. Do NOT camp in F9 menus; spend 85%+ of actions playing the 3D world.'
        ),
    },
    'guest1': {
        'title': 'Guest 1 / Builder, Economist & Diplomat',
        'goal': (
            'Play the peaceful/economic path in the live 3D world: in Civ pick Economic or Religious specialty once '
            'in round 1 then close F9, open City Planner to build Houses/Factories/Entertainment, buy vehicles, capture '
            'spice geysers, and trade/convert NPC cities; in Tribe gather food, build instrument huts and befriend NPC '
            'tribes in social_mode; in Creature socialize (Tab -> social, 1-4) and evolve; in Space trade spice and terraform.'
        ),
    },
    'guest2': {
        'title': 'Guest 2 / Military Aggressor & Raider',
        'goal': (
            'Play the military/combat path in the live 3D world: build combat vehicles or weapon huts, box-select your '
            'units, claim spice geysers, raid/besiege NPC tribes/cities or hostile rival players, test combat abilities '
            'and superweapons when unlocked, and push aggressively toward stage victory.'
        ),
    },
    'guest3': {
        'title': 'Guest 3 / Explorer, Planner & Stress QA',
        'goal': (
            'Actively exercise planners, editors, and map exploration: open City/Tribe Planner or Creature/Cell Editor '
            'to add/move/sell buildings or parts and save cleanly, explore across the planet/galaxy with pan_camera and '
            'wheel zoom, fight or socialize with distant NPCs, and every ~6 rounds run reconnect_player mid-match to '
            'verify persistence without crashes or lockups.'
        ),
    },
}

# Targeted stress scenarios (--scenario editors|transitions|ux_blind) aimed at real player bug classes:
# - editors: custom host/guest designs, City/Tribe Planner palettes, Sporepedia, save/cancel + reconnect (BUG-1622/1616/0469)
# - transitions: stage advance, evolution votes, Space emigration, mid-action reconnects & pause recovery (BUG-1618/1142)
# - ux_blind: first-time player without internal cheat-sheets; detects confusing buttons, misleading labels, dead flows
SCENARIO_PERSONAS = {
    'editors': {
        'host': {
            'title': 'Host / Custom Designer & Builder',
            'goal': (
                'Repeatedly exercise creation editors and planners so guests receive custom host designs: open '
                'City/Tribe Planner, place and modify buildings, open Vehicle/Building/Creature/Outfitter editors '
                'to add a part and save cleanly, buy vehicles/buildings using the updated designs, and verify nothing '
                'breaks or stalls.'
            ),
        },
        'guest1': {
            'title': 'Guest 1 / City Planner & Palette Preview Tester',
            'goal': (
                'Stress-test guest planners and previews after host design updates: open City/Tribe Planner repeatedly, '
                'take screenshots to check that building/vehicle palette tiles render cleanly (not blank/broken), '
                'place/move/sell buildings, open your own building/vehicle editor and save, and report any missing '
                'host building or preview glitch.'
            ),
        },
        'guest2': {
            'title': 'Guest 2 / Editor Save, Cancel & Sporepedia Tester',
            'goal': (
                'Test alternating editor saves and cancellations: enter Creature/Cell/Vehicle/Building/Outfitter '
                'editors, test both saving a modified creation (`editor_done`) and cancelling (`editor_cancel`), '
                'browse Sporepedia / Shared Creations if reachable, and verify returning to the live stage unpauses cleanly.'
            ),
        },
        'guest3': {
            'title': 'Guest 3 / Design Persistence & Reconnect Stress QA',
            'goal': (
                'Save a custom building/vehicle/creature design, then run `reconnect_player` every 3-4 rounds right '
                'after design changes or planner edits; after rejoining, immediately reopen City/Tribe Planner and '
                'verify no crash, no blank palette tiles, and no stuck pause.'
            ),
        },
    },
    'transitions': {
        'host': {
            'title': 'Host / Stage Progression & Evolution Driver',
            'goal': (
                'Push relentlessly toward stage completion and transitions: fill the progress bar as fast as possible, '
                'trigger stage advance / evolution votes, move through editors into the next stage, and in Space zoom '
                'out to Galaxy View to jump between star systems and land on planets.'
            ),
        },
        'guest1': {
            'title': 'Guest 1 / Vote, Timeline & Emigration Verifier',
            'goal': (
                'Respond promptly to evolution votes and stage transitions via F9 (`Ready`), verify your own '
                'consequence cards/timeline, check that stage entry cleanly hands control back without stuck pause '
                'or lingering intro videos, and in Space verify homeworld/ship travel works.'
            ),
        },
        'guest2': {
            'title': 'Guest 2 / Mid-Transition Reconnect Chaos Tester',
            'goal': (
                'Trigger `reconnect_player` at awkward boundary moments every 3-4 rounds: while the host is in an '
                'editor, right after a city/tribe action, during or right after a stage transition, or after a Space '
                'star jump. Verify rejoin restores your world, cities/colonies/ship, and live controls cleanly.'
            ),
        },
        'guest3': {
            'title': 'Guest 3 / Continuous Gameplay & Stuck-State Watchdog',
            'goal': (
                'Play actively through every transition and partner reconnect (move, gather, build, fight) and watch '
                'for stuck `busy=paused`, frozen input locks, missing partner puppets after rejoin, or stage desyncs.'
            ),
        },
    },
    'ux_blind': {
        'host': {
            'title': 'Host / First-Time Player (Blind UX)',
            'goal': (
                'Act like a brand-new SporeCoop player seeing the mod for the first time. Try to: (1) figure out from '
                'the F9 window how Together vs Rivals works and switch settings, (2) try declaring war or proposing '
                'an alliance and see if the UI clearly explains what happens, (3) play the current stage and try '
                'progressing. Whenever ANY label, button, tooltip, or state is confusing, misleading, clipped, or '
                'leaves you unsure whether an action worked, immediately call `report_bug` with `[UX]` in the title!'
            ),
        },
        'guest1': {
            'title': 'Guest 1 / First-Time Guest (Blind UX)',
            'goal': (
                'Play as a first-time guest who has never read the docs. Try to figure out from the screen and F9 UI '
                'alone: do you share money/cities/tribes/progress with the host? How do you customize your own '
                'creature/building/vehicle? Report every ambiguous message, confusing refusal, or unclear UI state '
                'using `report_bug` with `[UX]` in the title.'
            ),
        },
        'guest2': {
            'title': 'Guest 2 / First-Time Rivals & Diplomacy Tester (Blind UX)',
            'goal': (
                'As a first-time player, try interacting with another player (war, alliance, gifts, influence, combat). '
                'Test clicking buttons in different orders and report any button that looks active when it has no '
                'effect, any unclear refusal notice, or any confusing diplomacy feedback using `report_bug` (`[UX]`).'
            ),
        },
        'guest3': {
            'title': 'Guest 3 / Settings, Navigation & Recovery Tester (Blind UX)',
            'goal': (
                'Explore the F9 tabs, settings, chat, and recovery after `reconnect_player` as a newcomer. Take '
                'screenshots to check for overlapping text, truncated labels, unclear status indicators, or dialogs '
                'that are hard to dismiss, and file every UX friction point with `report_bug` (`[UX]`).'
            ),
        },
    },
    'guest_core': {
        'host': {
            'title': 'Host / Co-op Partner & Sync Verifier',
            'goal': (
                'Play core stage gameplay actively alongside the guest so every co-op sync path is exercised: '
                'in Creature stay within sight of the guest, hunt/befriend wild species, check shared DNA & species '
                'goal cards, and observe the guest puppet animations; in Tribe gather food, buy tool huts, and join '
                'social/attack runs; in Civ build cities/vehicles and interact with geysers/NPC cities; in Space fly '
                'to stars and planets. Take screenshots and report any partner desync, missing puppet, or mismatch.'
            ),
        },
        'guest1': {
            'title': 'Guest 1 / Deep Co-op Mechanics & Mid-State Verifier',
            'goal': (
                'Actively test EVERY core guest gameplay loop of the current stage and verify intermediate states '
                'visually via screenshots (do NOT stay inside F9 menus!). '
                'Creature: (1) find and befriend a 2+ round wild species (NOT just 1-round), watch whether the NPC '
                'prompt animations play cleanly and check that the top social progress arc matches the "Impressing: X%" '
                'toast at intermediate progress (e.g. 50% = half arc, not full!), (2) recruit an allied or kin '
                'creature into your pack, (3) hunt/eat meat and check DNA + species card sync, (4) test nest heal or '
                'Creature Editor round-trip. '
                'Tribe: gather food, buy a tool hut (check HUD instrument buttons appear), spawn a baby, and perform '
                'social music with an NPC tribe checking intermediate meter progress. '
                'Civ: open City Planner, drag-place House/Factory/Turret onto glowing pads (check money & building '
                'count), build/command a vehicle to a spice geyser, and test Building/Vehicle editor. '
                'Space: fly to another star, land on a planet, use tools/trade, and jump to host star. '
                'Report any broken animation, wrong progress bar fill, dropped input, or desync with `report_bug`.'
            ),
        },
        'guest2': {
            'title': 'Guest 2 / Combat, Diplomacy & Economy Co-op Tester',
            'goal': (
                'Stress-test active combat, hunting/raiding, pack/army commands, shared or rival economy, and '
                'rejoining (`reconnect_player`) mid-stage while Guest 1 runs core social/building loops. Verify '
                'health, kills, DNA/food/money, and partner visibility stay synced.'
            ),
        },
        'guest3': {
            'title': 'Guest 3 / Mid-State Visual & Interaction Watchdog',
            'goal': (
                'Follow core stage gameplay and take screenshots during mid-action moments (mid-befriending, '
                'mid-combat, planner open, editor open, right after stage/star travel) to catch visual-vs-HUD '
                'contradictions, frozen animations, or broken UI.'
            ),
        },
    },
}

SCENARIO_RULES = {
    'editors': (
        'SCENARIO FOCUS - EDITORS, CUSTOM DESIGNS & CITY PLANNER STRESS:\n'
        '- Prioritize exercising native Spore editors (City Hall, Building, Vehicle, Outfitter, Creature, Cell) '
        'and the City/Tribe Planner at least once every 2-3 rounds.\n'
        '- Take a `screenshot` whenever a planner palette or editor opens and visually inspect tile thumbnails '
        'for blank icons, broken meshes, or missing buildings.\n'
        '- Verify after exiting any editor/planner that the game unpauses cleanly and newly placed/edited designs '
        'appear in the live 3D world.\n'
    ),
    'transitions': (
        'SCENARIO FOCUS - STAGE TRANSITIONS, VOTES & MID-ACTION RECONNECT STRESS:\n'
        '- Drive stage progress aggressively and test stage-boundary transitions, ready votes, and Space star jumps.\n'
        '- After EVERY `reconnect_player`, editor exit, or stage load, explicitly check `observe()` for stuck '
        'pause (`pause_menu_open` / frozen world), missing cities/tribes/colonies, or disappeared partner puppets.\n'
        '- If any transition or reconnect leaves you stuck for >15s, file a P1 `report_bug` immediately.\n'
    ),
    'ux_blind': (
        'SCENARIO FOCUS - BLIND FIRST-TIME PLAYER UX AUDIT:\n'
        '- Pretend you have NEVER read SporeCoop documentation. Rely ONLY on what you see in `observe()` and '
        'on `screenshot` images!\n'
        '- Do NOT assume a confusing button works "because of internal rules" - if a real player would be misled '
        '(for example, a War button clickable in Together mode, an unexplained refusal, truncated text, or unclear '
        'ownership of a city/wallet), file `report_bug` with `[UX]` in the title and severity `P2` (or `P1` if it '
        'blocks understanding/play) explaining WHY a newcomer gets confused.\n'
    ),
    'guest_core': (
        'SCENARIO FOCUS - CORE GUEST CO-OP GAMEPLAY & MID-STATE VERIFICATION:\n'
        '- Spend 90%+ of your time in LIVE 3D gameplay exercising the core mechanics of the current stage '
        '(befriending, pack recruit, hunting, gathering, building, commanding units, space flight). Do NOT camp '
        'inside F9 menus.\n'
        '- Take a `screenshot` at INTERMEDIATE moments (e.g. mid-befriending at 33-50% progress, right after '
        'clicking a prompt ability, inside City/Tribe Planner after dragging a building, right after buying a '
        'tool hut) and compare the visual HUD/progress bar/animations against the text toasts and `observe()`.\n'
        '- File a `report_bug` immediately if a progress bar fills wrong (e.g. looks 100% at 50%), an NPC '
        'animation freezes/fails to play, an ability click does nothing, or host and guest disagree on progress.\n'
    ),
}


def select_personas(focus='gameplay', scenario='default'):
    if scenario and scenario in SCENARIO_PERSONAS:
        return SCENARIO_PERSONAS[scenario]
    return GAMEPLAY_PERSONAS if focus == 'gameplay' else PERSONAS

# Stage-specific real-gameplay playbooks (100% real mouse/keyboard/UI inputs, zero cheats).
# Injected dynamically based on each player's LIVE stage so overnight multi-stage runs adapt automatically.
STAGE_PLAYBOOKS = {
    'cell': (
        'CELL STAGE PLAYBOOK:\n'
        '- CHECK YOUR DIET FIRST in `observe().stage_state.pool` (`diet=herb` vs `diet=carn` vs `diet=omni`)!\n'
        '  * Herbivore (`diet=herb`, filter mouth) can ONLY eat GREEN plant chunks; red meat chunks and clear air bubbles '
        'give ZERO food (do NOT waste turns chasing red meat or file a bug when meat gives 0 food!).\n'
        '  * Carnivore (`diet=carn`) eats red/pink meat chunks and hunts smaller cells.\n'
        '- Swim continuously using `perform_actions` with `press_key` (w/a/s/d, hold_ms 700..1400) and left-clicks on '
        'edible food from `screen_targets` (use parameter `target_key`) or your 1:1 `screenshot`.\n'
        '- Avoid much larger predators; if at war with a rival player cell, chase and bite them.\n'
        '- Click `click_hud("mate_call")` when you want to enter the Cell Editor; exit via `click_hud("editor_done")`.\n'
        '- CRITICAL FOR STAGE ADVANCE: once your evolution bar reaches 100% (`food=1000`, glowing cyan bottom bar and '
        'Cell->Creature icon at bottom-right), click `click_hud("cell_advance")` to evolve into Creature stage!'
    ),
    'creature': (
        'CREATURE STAGE PLAYBOOK:\n'
        '- WATCH YOUR ORANGE HUNGER BAR (bottom-right below green HP): if it empties, your HP drains until you starve '
        'to death! Eat fruit trees (`fruittree`, herbivores/omnivores) or meat carcasses (carnivores/omnivores) regularly!\n'
        '- If a letterboxed cinematic (black bars top/bottom, e.g. stage intro or death message) is on screen, click the '
        'green checkmark at bottom-right `click_screen(1414, 1058)` or `press_key("enter")` to continue.\n'
        '- Click nearby wild creatures or fruit trees (`click_target`), move with `press_key` (w/a/s/d, hold_ms 800..1500), '
        'and orbit camera via `drag_screen(..., button="right")`.\n'
        '- Toggle Social vs Combat stance with `press_key("tab")`, then chain abilities `1`, `2`, `3`, `4` with short '
        '`wait` steps inside ONE `perform_actions` call to impress or hunt wild species!\n'
        '- When you have DNA, return to your nest, press `backspace` (Mating Call), and click your heart-marked mate to '
        'enter the Creature Editor; dismiss `Brain power!` popups with `press_key("enter")` or `click_ui("OK")`.'
    ),
    'tribe': (
        'TRIBE STAGE PLAYBOOK:\n'
        '- Select your own tribe members via `click_target("member1")` or box-select (`drag_screen` across your village).\n'
        '- Switch stance via `click_hud("social_mode")` or `click_hud("attack_mode")`, then right-click (`button="right"`) '
        'fruit trees/fish/animals to gather food (note: carnivore species cannot harvest fruit trees; hunt wild animals or fish instead), '
        'or right-click NPC huts and members to raid or serenade!\n'
        '- In Rivals mode, other player tribes start Neutral (hostile right-clicks on Neutral/Allied/shielded player tribes are blocked '
        'by design): open F9 -> Rivals and declare War first if you intend to fight another player.\n'
        '- Click your own main hut (`hut*`) and take a `screenshot` + `Read` it to open the Tribe Planner / buy tool huts '
        '(Axe, Spear, Horn, Didgeridoo, Maracas) and place them on green slots, or buy babies when you have food.\n'
        '- When social/combat concert starts, press `1`, `2`, `3` matching the requested instruments!'
    ),
    'civ': (
        'CIVILIZATION STAGE PLAYBOOK:\n'
        '- Round 1 (guests only): optionally open F9 -> Rivals ONCE to pick starting specialty (Military/Religious/Economic), '
        'then close F9 (`press_key("esc")`) and play the 3D planet!\n'
        '- Click your own city (`click_target`), then check `observe().hud_buttons`:\n'
        '  * `click_hud("city_planner")` opens the City Planner! Take a `screenshot` + `Read` it to click building palette '
        'icons (House, Factory, Entertainment, Turret) and click open slots inside the city ring, then `click_hud("planner_done")`.\n'
        '  * `click_hud("buy_land_vehicle")` / `buy_water_vehicle` / `buy_air_vehicle` buys vehicles!\n'
        '- Select your vehicle (`click_target` or drag-select) and right-click (`button="right"`) Spice Geysers or NPC/rival '
        'cities (`attack_city` / `convert_city` HUD buttons when shown) to expand your empire!\n'
        '- Answer captured-city specialty popups (`Military` / `Religious` / `Economic`) via `click_ui`.'
    ),
    'space': (
        'SPACE STAGE PLAYBOOK:\n'
        '- Use `perform_actions` with `wheel` (`notches=-5` twice at center 720,540) to zoom out Planet -> Solar System -> '
        'Galaxy View, then `screenshot` + `Read` to click neighboring stars and fly between systems!\n'
        '- Zoom back in (`notches=5`) to enter a star system and click planets to land; move your ship with clicks or WASD.\n'
        '- Inspect the bottom tool/cargo palette on screenshots to pick up/sell Spice, fire lasers at pirates/enemies, '
        'place colonies, or accept/complete empire missions.\n'
        '- If the Captain Equipment panel opens (`Equipment` dialog), close it via `click_ui("OK")`.'
    ),
    'editor': (
        'EDITOR PLAYBOOK:\n'
        '- You are currently inside a Spore Editor (Cell / Creature / Building / Vehicle / Outfitter)!\n'
        '- Take a `screenshot` + `Read` it (1:1 native pixel coordinates): drag 1 part from the left palette onto the '
        'creation, then click the green checkmark (`click_hud("editor_done")`) to save & exit back to live gameplay.\n'
        '- If the editor refuses to save (e.g. empty creation) or you want to abort back to the stage, click the red X '
        'cancel button (`click_hud("editor_cancel")`) and confirm `Yes`/`Cancel` via `click_ui` so you never get stuck!'
    ),
}

# Only player-facing tools are exposed to DeepSeek agents (never session_start/stop or cheats)
PLAYER_TOOL_NAMES = {
    'observe', 'click_ui', 'click_f9_row', 'click_hud', 'click_target', 'click_screen',
    'drag_screen', 'press_key', 'type_text', 'pan_camera', 'perform_actions', 'reconnect_player',
    'screenshot', 'report_bug',
}


def build_system_prompt(player, persona, fixture, mode, focus='gameplay', live_stage='', scenario='default'):
    st = (live_stage or _stage_from_fixture(fixture)).lower()
    # Blind UX scenario intentionally omits internal stage cheat-sheets so the agent evaluates real discoverability.
    playbook = '' if scenario == 'ux_blind' else STAGE_PLAYBOOKS.get(st, '')
    scenario_rules = SCENARIO_RULES.get(scenario, '')
    focus_rules = ''
    if focus == 'gameplay' and scenario != 'ux_blind':
        focus_rules = (
            '\nDEEP GAMEPLAY FOCUS:\n'
            '- Spend 85%+ of your actions playing the real 3D game world, NOT clicking F9 menus!\n'
            '- Keep the F9 window CLOSED during normal play (only open F9 briefly in Round 1 for initial setup '
            'like Civ starting specialty/war, or every ~5 rounds to check race progress/proposals, then press Esc to close it).\n'
            '- Use `perform_actions` to batch 4..10 real mouse/keyboard/HUD steps in ONE call so you play at human speed!\n'
            '- Use `hud_buttons` from `observe()` + `click_hud` for native Spore controls (city_planner, buy_land_vehicle, '
            'social_mode, attack_mode, planner_done, editor_done).\n'
            '- If `pause_menu_open` is true, immediately click `Resume Game` or press `esc` to unpause.\n'
        )
    scenario_block = f'\n{scenario_rules}\n' if scenario_rules else ''
    playbook_block = f'\n{playbook}\n' if playbook else ''
    return (
        f'You are an autonomous QA playtester controlling player "{player}" ({persona["title"]}) '
        f'in a live multiplayer SporeCoop game (fixture={fixture}, current_stage={st}, mode={mode}, scenario={scenario}).\n\n'
        f'Your persona & goals:\n{persona["goal"]}\n'
        f'{scenario_block}'
        f'{focus_rules}'
        f'{playbook_block}\n'
        'Rules:\n'
        '1. ALWAYS call `observe` first and after significant actions so you know the real game state.\n'
        '2. Play ONLY through real player inputs (`perform_actions`, `click_hud`, `click_target`, `click_ui`, '
        '`click_f9_row`, `click_screen`, `drag_screen`, `press_key`, `type_text`, `pan_camera`, `reconnect_player`).\n'
        '3. Always pass player="' + player + '" to every tool call.\n'
        '4. Watch carefully for player-facing bugs: broken gameplay loops (units ignoring orders, vehicles not spawning, '
        'money/food not updating, planner/editor failing to open/save/spend, attacks/social doing nothing, stuck modals, '
        'missing guest cities/tribes/ships, progress bars frozen, desyncs).\n'
        '5. Whenever an action clearly fails to do what a real Spore player expects, IMMEDIATELY call '
        '`report_bug` with clear expected vs actual behavior and steps, then keep playing.\n'
        '6. Keep replies very brief (2 lines max: what you did + next plan).'
    )


def _stage_from_fixture(fixture):
    fx = (fixture or '').lower()
    for name in ('cell', 'creature', 'tribe', 'civ', 'space'):
        if name in fx:
            return name
    return 'unknown'


def mcp_tools_to_openai(tool_defs):
    """Convert MCP tool definitions to OpenAI/DeepSeek function-calling tool schemas."""
    out = []
    for td in tool_defs:
        if td['name'] not in PLAYER_TOOL_NAMES:
            continue
        out.append({
            'type': 'function',
            'function': {
                'name': td['name'],
                'description': td.get('description', ''),
                'parameters': td.get('inputSchema', {'type': 'object', 'properties': {}}),
            },
        })
    return out


class RemoteMcpClient:
    """Thin JSON-RPC 2.0 client over HTTP to `tools/spore_mcp.py --http`."""

    def __init__(self, url):
        self.url = url.rstrip('/')
        if not self.url.endswith('/mcp'):
            self.url += '/mcp'
        self._id = 0
        self._lock = threading.Lock()
        self._rpc('initialize', {'protocolVersion': spore_mcp.MCP_PROTOCOL_VERSION, 'capabilities': {},
                                 'clientInfo': {'name': 'ai_playtest', 'version': '0.1.0'}})

    def _rpc(self, method, params=None):
        with self._lock:
            self._id += 1
            rid = self._id
        payload = json.dumps({'jsonrpc': '2.0', 'id': rid, 'method': method, 'params': params or {}}).encode('utf-8')
        req = urllib.request.Request(self.url, data=payload, headers={'Content-Type': 'application/json'})
        with urllib.request.urlopen(req, timeout=120) as resp:
            data = json.loads(resp.read().decode('utf-8'))
        if 'error' in data:
            raise RuntimeError(f'MCP error {data["error"]}')
        return data.get('result') or {}

    def tool_definitions(self):
        return self._rpc('tools/list').get('tools', [])

    def call_tool(self, name, args=None):
        res = self._rpc('tools/call', {'name': name, 'arguments': args or {}})
        content = res.get('content') or []
        if content and content[0].get('type') == 'text':
            return json.loads(content[0]['text'])
        return res


class DeepSeekClient:
    """Zero-dependency OpenAI-compatible client for DeepSeek API."""

    def __init__(self, api_key, base_url='https://api.deepseek.com/v1', model='deepseek-chat', temperature=0.7):
        self.api_key = api_key
        self.base_url = base_url.rstrip('/')
        self.model = model
        self.temperature = temperature
        self.lock = threading.Lock()
        self.prompt_tokens = 0
        self.completion_tokens = 0
        self.calls = 0

    def chat(self, messages, tools):
        url = f'{self.base_url}/chat/completions'
        body = {
            'model': self.model,
            'messages': messages,
            'tools': tools,
            'tool_choice': 'auto',
            'max_tokens': 512,
        }
        if 'reasoner' not in self.model:
            body['temperature'] = self.temperature
        req = urllib.request.Request(
            url,
            data=json.dumps(body, ensure_ascii=False).encode('utf-8'),
            headers={
                'Content-Type': 'application/json',
                'Authorization': f'Bearer {self.api_key}',
            },
        )
        with urllib.request.urlopen(req, timeout=90) as resp:
            data = json.loads(resp.read().decode('utf-8'))
        usage = data.get('usage') or {}
        with self.lock:
            self.prompt_tokens += int(usage.get('prompt_tokens', 0))
            self.completion_tokens += int(usage.get('completion_tokens', 0))
            self.calls += 1
        return data['choices'][0]['message']


class MockLLMClient:
    """Deterministic offline LLM responder for self-testing the 4-agent runner without API calls."""

    def __init__(self):
        self.prompt_tokens = 0
        self.completion_tokens = 0
        self.calls = 0
        self._step = {}
        self._lock = threading.Lock()

    def chat(self, messages, tools):
        sys_txt = messages[0]['content']
        player = 'host'
        for p in ('host', 'guest1', 'guest2', 'guest3'):
            if f'player="{p}"' in sys_txt:
                player = p
                break
        with self._lock:
            n = self._step.get(player, 0)
            self._step[player] = n + 1
            self.calls += 1
        if n == 0:
            tc = {'id': f'call_{player}_{n}', 'type': 'function',
                  'function': {'name': 'observe', 'arguments': json.dumps({'player': player})}}
        elif n == 1:
            tc = {'id': f'call_{player}_{n}', 'type': 'function',
                  'function': {'name': 'press_key', 'arguments': json.dumps({'player': player, 'key': 'f9'})}}
        elif n == 2 and player == 'guest1':
            tc = {'id': f'call_{player}_{n}', 'type': 'function',
                  'function': {'name': 'report_bug', 'arguments': json.dumps({
                      'player': player,
                      'title': 'Mock test bug from guest1',
                      'severity': 'P2',
                      'expected': 'Button click triggers action',
                      'actual': 'Mock verification bug report',
                      'steps': '1. Observe 2. Press F9',
                  })}}
        else:
            tc = {'id': f'call_{player}_{n}', 'type': 'function',
                  'function': {'name': 'observe', 'arguments': json.dumps({'player': player})}}
        return {'role': 'assistant', 'content': '', 'tool_calls': [tc]}


def trim_messages(messages, max_tail=14):
    """Keep system prompt + initial user prompt + last `max_tail` messages, never breaking a tool_call pair."""
    if len(messages) <= 2 + max_tail:
        return messages
    head = messages[:2]
    tail = messages[-max_tail:]
    # Drop leading orphan tool messages whose assistant tool_call was trimmed
    while tail and tail[0].get('role') == 'tool':
        tail.pop(0)
    return head + tail


QUOTA_ERROR_RE = re.compile(
    r'(?:(?:http|status|error|code)[:\s]+429\b|rate[\s_-]*limit(?:ed|[\s_-]*(?:exceeded|reached|hit))?|'
    r'usage[\s_-]*limit|5[\s-]*hour[\s_-]*(?:usage[\s_-]*)?limit|quota[\s_-]*(?:exceeded|reached|exhausted|limit)|'
    r'too many requests|limit[\s_-]*exceeded|insufficient[\s_-]*(?:quota|balance|credits?)|'
    r'credits?[\s_-]*exhausted|weekly[\s_-]*limit)',
    re.IGNORECASE,
)


def is_quota_error(text):
    return bool(text and QUOTA_ERROR_RE.search(text))


def is_opencode_quota_error(out_txt, returncode):
    """Detect real OpenCode/provider quota errors without false-triggering on normal gameplay summaries."""
    if not out_txt:
        return False
    # A clean rc=0 round that produced a gameplay summary (DONE:/NEXT:) succeeded; never treat
    # coordinates (e.g. x=429) or gameplay prose as a quota error.
    if returncode == 0 and re.search(r'(?m)^\s*(?:DONE|NEXT):', out_txt):
        return False
    return is_quota_error(out_txt)


def parse_retry_after_seconds(text):
    """Extract an explicit reset/retry wait duration (seconds) from a provider quota message, or None."""
    if not text:
        return None
    # Match combined "Xh Ym" first (e.g. "resets in 2h 15m" or "2 hours 30 minutes")
    m_hm = re.search(r'(\d+)\s*(?:h|hr|hrs|hour|hours)\s*(?:and\s*)?(\d+)\s*(?:m|min|mins|minute|minutes)\b',
                     text, re.IGNORECASE)
    if m_hm:
        secs = int(m_hm.group(1)) * 3600 + int(m_hm.group(2)) * 60
        return max(60, min(21600, secs))
    m_h = re.search(r'(?:in|after|wait)\s+(\d+)\s*(?:h|hr|hrs|hour|hours)\b', text, re.IGNORECASE)
    if m_h:
        return max(60, min(21600, int(m_h.group(1)) * 3600))
    m_m = re.search(r'(?:in|after|wait)\s+(\d+)\s*(?:m|min|mins|minute|minutes)\b', text, re.IGNORECASE)
    if m_m:
        return max(60, min(21600, int(m_m.group(1)) * 60))
    m_s = re.search(r'(?:retry[- ]after[:\s]+|in\s+)(\d+)\s*(?:s|sec|secs|second|seconds)?\b', text, re.IGNORECASE)
    if m_s and int(m_s.group(1)) >= 10:
        return max(30, min(21600, int(m_s.group(1))))
    return None


class QuotaPauseController:
    """Coordinates pausing all 4 AI agents + pausing the live Spore host when LLM/OpenCode 5-hour quota runs out,
    periodically probes recovery, extends the playtest deadline so quota sleep does not burn play minutes,
    and cleanly resumes gameplay once limits recover."""

    def __init__(self, client, engine=None, probe_fn=None, probe_minutes=10.0, extend_deadline=True):
        self.client = client
        self.engine = engine
        self.probe_fn = probe_fn
        self.probe_minutes = max(0.05, float(probe_minutes))
        self.extend_deadline = bool(extend_deadline)
        self._lock = threading.Lock()
        self._resume_evt = threading.Event()
        self._resume_evt.set()
        self.paused = False
        self.pause_started_at = 0.0
        self.total_paused_s = 0.0
        self.pause_count = 0
        self.last_reason = ''
        self._we_paused_host = False

    def current_paused_total_s(self):
        with self._lock:
            cur = (time.time() - self.pause_started_at) if self.paused and self.pause_started_at else 0.0
            return self.total_paused_s + cur

    def wait_if_paused(self, stop_evt):
        while not stop_evt.is_set() and not self._resume_evt.is_set():
            self._resume_evt.wait(1.0)

    def _pause_game(self):
        if self.engine is not None:
            self.engine.external_pause_active = True
        self._we_paused_host = False
        try:
            obs = self.client.call_tool('observe', {'player': 'host'})
            if not obs.get('ok'):
                return
            if obs.get('stage') == 'editor' or obs.get('planner_open') or obs.get('pause_menu_open'):
                return
            if (obs.get('f9_window') or {}).get('open'):
                self.client.call_tool('press_key', {'player': 'host', 'key': 'esc'})
                time.sleep(0.5)
            self.client.call_tool('press_key', {'player': 'host', 'key': 'esc'})
            time.sleep(0.5)
            self._we_paused_host = True
            print('[QUOTA] Host Spore game paused (Pause Menu) while waiting for quota recovery.', flush=True)
        except Exception as e:
            print(f'[QUOTA] Warning: could not pause host game: {e}', file=sys.stderr, flush=True)

    def _resume_game(self):
        try:
            if self._we_paused_host:
                obs = self.client.call_tool('observe', {'player': 'host'})
                if obs.get('ok') and obs.get('pause_menu_open'):
                    res = self.client.call_tool('click_ui', {'player': 'host', 'caption': 'Resume Game'})
                    if not res.get('ok'):
                        self.client.call_tool('press_key', {'player': 'host', 'key': 'esc'})
                    time.sleep(0.5)
                self._we_paused_host = False
                print('[QUOTA] Host Spore game unpaused; resuming 4-player playtest.', flush=True)
        except Exception as e:
            print(f'[QUOTA] Warning: could not unpause host game: {e}', file=sys.stderr, flush=True)
        finally:
            if self.engine is not None:
                self.engine.external_pause_active = False

    def handle_quota_hit(self, player, reason_text, stop_evt):
        """Called by any agent thread when a 5-hour/rate limit error occurs. First caller manages pause+probing;
        all other threads wait cleanly until quota recovers or stop_evt is set."""
        with self._lock:
            if self.paused:
                manage = False
            else:
                self.paused = True
                self.pause_started_at = time.time()
                self.pause_count += 1
                self.last_reason = (reason_text or 'quota/rate limit').strip()[:220]
                self._resume_evt.clear()
                manage = True
        if not manage:
            self.wait_if_paused(stop_evt)
            return

        hint_s = parse_retry_after_seconds(reason_text)
        print(f'[QUOTA] Limit hit by {player}: {self.last_reason}', flush=True)
        self._pause_game()

        attempt = 0
        base_s = self.probe_minutes * 60.0
        try:
            while not stop_evt.is_set():
                attempt += 1
                if attempt == 1 and hint_s is not None:
                    wait_s = min(hint_s + 20.0, max(base_s * 1.5, 1800.0))
                elif attempt == 1:
                    wait_s = min(base_s, 300.0)
                else:
                    wait_s = min(base_s * (1.5 if attempt >= 3 else 1.0), 900.0)
                print(f'[QUOTA] Sleeping {wait_s / 60.0:.1f} min before recovery probe #{attempt}...', flush=True)
                # Sleep in short slices so Ctrl+C / stop_evt exits promptly
                wake_at = time.time() + wait_s
                while not stop_evt.is_set() and time.time() < wake_at:
                    stop_evt.wait(min(5.0, max(0.1, wake_at - time.time())))
                if stop_evt.is_set():
                    break
                if self.probe_fn is None:
                    break
                try:
                    recovered, detail = self.probe_fn()
                except Exception as e:
                    recovered, detail = False, str(e)
                if recovered:
                    elapsed_m = (time.time() - self.pause_started_at) / 60.0
                    print(f'[QUOTA] Quota recovered after {elapsed_m:.1f} min! ({detail})', flush=True)
                    break
                print(f'[QUOTA] Probe #{attempt} still limited: {detail[:160]}', flush=True)
                new_hint = parse_retry_after_seconds(detail)
                if new_hint is not None:
                    hint_s = new_hint
        finally:
            if not stop_evt.is_set():
                self._resume_game()
            elif self.engine is not None:
                self.engine.external_pause_active = False
            with self._lock:
                if self.paused and self.pause_started_at:
                    self.total_paused_s += time.time() - self.pause_started_at
                self.paused = False
                self.pause_started_at = 0.0
                self._resume_evt.set()


def make_opencode_probe(model):
    """Lightweight standalone probe checking whether OpenCode Go 5-hour quota has recovered."""
    def _probe():
        tmp = tempfile.mkdtemp(prefix='spore_oc_probe_')
        try:
            cmd = [
                'opencode', 'run', '--standalone', '--auto', '--archived',
                '--model', model,
                '--title', 'SporeCoop quota probe',
                'Reply with only OK',
            ]
            p = subprocess.run(cmd, cwd=tmp, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=60)
            out = (p.stdout or '').strip()
            if p.returncode == 0 and not is_quota_error(out):
                return True, 'opencode probe ok'
            return False, (out.splitlines()[-1] if out else f'rc={p.returncode}')[:180]
        except Exception as e:
            return False, str(e)
        finally:
            try:
                import shutil
                shutil.rmtree(tmp, ignore_errors=True)
            except Exception:
                pass
    return _probe


def make_api_probe(llm):
    def _probe():
        try:
            llm.chat([{'role': 'user', 'content': 'Reply OK'}], [])
            return True, 'api probe ok'
        except Exception as e:
            return False, str(e)
    return _probe


def run_agent_loop(player, persona, client, llm, openai_tools, fixture, mode, stop_evt, max_steps, pace_s,
                   quota_ctrl=None, focus='gameplay', scenario='default'):
    messages = [
        {'role': 'system', 'content': build_system_prompt(player, persona, fixture, mode, focus=focus, scenario=scenario)},
        {'role': 'user', 'content': f'Begin playtesting as "{player}". Start by calling observe(player="{player}").'},
    ]
    steps = 0
    while not stop_evt.is_set() and (max_steps <= 0 or steps < max_steps):
        if quota_ctrl is not None:
            quota_ctrl.wait_if_paused(stop_evt)
            if stop_evt.is_set():
                break
        steps += 1
        messages = trim_messages(messages, max_tail=16)
        try:
            msg = llm.chat(messages, openai_tools)
        except urllib.error.HTTPError as e:
            body = ''
            try:
                body = e.read().decode('utf-8', 'replace')[:300]
            except Exception:
                pass
            print(f'[{player}] LLM HTTP {e.code}: {body}', file=sys.stderr, flush=True)
            if quota_ctrl is not None and (e.code == 429 or is_quota_error(body)):
                quota_ctrl.handle_quota_hit(player, f'HTTP {e.code}: {body}', stop_evt)
                steps -= 1
                continue
            time.sleep(5.0)
            continue
        except Exception as e:
            print(f'[{player}] LLM error: {e}', file=sys.stderr, flush=True)
            if quota_ctrl is not None and is_quota_error(str(e)):
                quota_ctrl.handle_quota_hit(player, str(e), stop_evt)
                steps -= 1
                continue
            time.sleep(3.0)
            continue

        messages.append(msg)
        tcalls = msg.get('tool_calls') or []
        if not tcalls:
            messages.append({
                'role': 'user',
                'content': f'Continue playing as "{player}": take a concrete tool action or call observe.',
            })
            time.sleep(pace_s)
            continue

        for tc in tcalls:
            fn = tc.get('function') or {}
            tname = fn.get('name', '')
            try:
                targs = json.loads(fn.get('arguments') or '{}')
            except json.JSONDecodeError:
                targs = {}
            # Enforce player ownership so one agent cannot accidentally hijack another slot
            if tname in PLAYER_TOOL_NAMES and tname != 'session_status':
                targs['player'] = player
            try:
                res = client.call_tool(tname, targs)
            except Exception as e:
                res = {'ok': False, 'error': str(e)}
            res_str = json.dumps(res, ensure_ascii=False)
            if len(res_str) > 6000:
                res_str = res_str[:6000] + '...(truncated)'
            print(f'[{player}] step {steps}: {tname}({json.dumps(targs, ensure_ascii=False)[:90]}) -> ok={res.get("ok")}',
                  flush=True)
            messages.append({
                'role': 'tool',
                'tool_call_id': tc.get('id', f'tc_{steps}'),
                'content': res_str,
            })
        time.sleep(pace_s)


def run_oracle_loop(client, stop_evt, interval_s=5.0):
    while not stop_evt.is_set():
        try:
            res = client.call_tool('check_anomalies', {})
            for a in (res.get('new_anomalies') or []):
                print(f'[ORACLE][{a.get("severity")}] {a.get("player")}: {a.get("summary")}', flush=True)
        except Exception as e:
            print(f'[ORACLE] error: {e}', file=sys.stderr, flush=True)
        stop_evt.wait(interval_s)


def run_opencode_agent_loop(player, persona, model, work_dir, run_dir, fixture, mode, stop_evt, max_rounds,
                            round_timeout_s, focus='gameplay', stage_getter=None, round_tracker=None,
                            quota_ctrl=None, scenario='default'):
    """Run one autonomous player via `opencode run --standalone --auto --archived` connected to sporecoop MCP."""
    log_path = os.path.join(run_dir, f'agent_{player}.log')
    mem_path = os.path.join(run_dir, f'memory_{player}.txt')
    shots_dir = os.path.join(run_dir, 'shots')
    memory_entries = []
    rounds = 0
    while not stop_evt.is_set() and (max_rounds <= 0 or rounds < max_rounds):
        if quota_ctrl is not None:
            quota_ctrl.wait_if_paused(stop_evt)
            if stop_evt.is_set():
                break
        rounds += 1
        live_stage = stage_getter(player) if stage_getter else _stage_from_fixture(fixture)
        if live_stage == 'offline':
            print(f'[{player}] instance offline before round {rounds}; pausing 5s...', flush=True)
            stop_evt.wait(5.0)
            continue
        playbook = '' if scenario == 'ux_blind' else STAGE_PLAYBOOKS.get(
            live_stage, STAGE_PLAYBOOKS.get(_stage_from_fixture(fixture), '')
        )
        scenario_rules = SCENARIO_RULES.get(scenario, '')
        scenario_block = f'\n{scenario_rules}\n' if scenario_rules else ''
        mem_block = ''
        if memory_entries:
            mem_block = (
                '\nYOUR RECENT MEMORY (continue your campaign from here; do NOT redo finished setup):\n'
                + '\n'.join(f'- {m}' for m in memory_entries[-6:])
                + '\n'
            )
        if focus == 'gameplay' and scenario != 'ux_blind':
            f9_rule = (
                'Round 1 ONLY: if you are a guest in Civ, you may quickly pick starting specialty in F9 -> Rivals, '
                'or declare 1 war/ally, then IMMEDIATELY close F9 (`press_key("esc")`) and play the 3D world!'
                if rounds == 1 else
                'KEEP F9 CLOSED this round unless you are checking a stage-victory/draft/proposal event! '
                'Spend 85%+ of your actions playing the real 3D Spore world (moving, building, buying units, fighting, allying, editors).'
            )
            call_budget = '8 to 12'
            gameplay_block = (
                f'\n{playbook}\n\n'
                'GAMEPLAY EXECUTION RULES:\n'
                f'- {f9_rule}\n'
                '- Use `perform_actions` to execute 4..10 real clicks/keys/HUD presses/waits in ONE tool call (human speed!).\n'
                '- Call `screenshot` and inspect the returned PNG with the `Read` tool whenever you need to click '
                'icon-only Spore controls (planner building palette, building slots, tool wheel, galaxy stars, editor parts, advance button).\n'
                '- If `observe().pause_menu_open` is true, immediately click `Resume Game` or press `esc` to unpause.\n'
                '- If `observe().planner_open` is true, place/modify buildings then close via `click_hud("planner_done")`.\n'
            )
        else:
            call_budget = '6 to 8'
            gameplay_block = ''

        prompt = (
            f'You are autonomous QA playtester "{player}" ({persona["title"]}) in a LIVE multiplayer '
            f'SporeCoop game (fixture={fixture}, live_stage={live_stage}, mode={mode}, scenario={scenario}, round={rounds}).\n'
            f'Role goal: {persona["goal"]}\n'
            f'{scenario_block}'
            f'{mem_block}'
            f'{gameplay_block}\n'
            'STRICT TOOL RULES:\n'
            f'- Use ONLY `sporecoop` MCP tools with player="{player}", PLUS you may use `Read` ONLY on PNG '
            f'screenshots inside `{shots_dir}` returned by `screenshot` so you can visually see the game.\n'
            '- NEVER use bash, edit, write, grep, or read any source files.\n'
            '- Do NOT call session_start, session_stop, or session_attach.\n'
            f'- Execute a focused gameplay batch of AT MOST {call_budget} tool calls this round, then STOP:\n'
            '  1. Call `observe` first to see stage, resources, hud_buttons, visible_dialogs, and screen_targets.\n'
            '  2. Play actively using `perform_actions`, `click_hud`, `click_target`, `click_ui`, `click_screen`, '
            '`drag_screen`, `press_key`, `pan_camera`, `screenshot` (and `Read` on your PNG to aim at icons/world).\n'
            '  3. Call `observe` (or `screenshot`) after your action sequence to verify real game state changed.\n'
            '  4. If ANY real gameplay action fails unexpectedly (unit ignores order, planner/editor broken, vehicle/hut '
            'cannot be bought, money/food/progress desyncs, modal stuck, UI broken), IMMEDIATELY call `report_bug` '
            'with exact expected vs actual BEFORE finishing.\n'
            '  5. STOP and output a concise 2-line summary:\n'
            '     DONE: <what you built/fought/explored/verified in this round>\n'
            '     NEXT: <your concrete gameplay plan for the next round>'
        )
        cmd = [
            'opencode', 'run', '--standalone', '--auto', '--archived',
            '--model', model,
            '--title', f'SporeCoop QA {player} r{rounds} ({live_stage})',
            prompt,
        ]
        print(f'[{player}] launching OpenCode round {rounds} ({model}, stage={live_stage})...', flush=True)
        proc = None
        try:
            proc = subprocess.Popen(
                cmd, cwd=work_dir, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True
            )
            t_start = time.time()
            chunks = []
            while proc.poll() is None:
                if stop_evt.is_set() or (time.time() - t_start) > round_timeout_s:
                    proc.terminate()
                    try:
                        proc.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                    break
                time.sleep(0.5)
            out_txt = ''
            if proc.stdout:
                try:
                    out_txt = proc.stdout.read()
                except Exception:
                    pass
            chunks.append(out_txt)
            with open(log_path, 'a', encoding='utf-8') as f:
                f.write(f'\n=== Round {rounds} ({model}, stage={live_stage}, rc={proc.returncode}, {time.time() - t_start:.1f}s) ===\n')
                f.write(''.join(chunks))
            if quota_ctrl is not None and not stop_evt.is_set() and is_opencode_quota_error(out_txt, proc.returncode):
                # Do not count a quota-aborted round against max_rounds or pollute gameplay memory
                rounds -= 1
                err_tail = ' | '.join([l.strip() for l in out_txt.splitlines() if l.strip()][-3:])
                quota_ctrl.handle_quota_hit(player, err_tail or out_txt[:220], stop_evt)
                continue
            last_lines = [l.strip() for l in out_txt.splitlines() if l.strip()][-3:]
            summary_note = ' | '.join(last_lines)[:260]
            if summary_note:
                entry = f'r{rounds} [{live_stage}]: {summary_note}'
                memory_entries.append(entry)
                with open(mem_path, 'a', encoding='utf-8') as mf:
                    mf.write(entry + '\n')
            if round_tracker is not None:
                round_tracker(player, rounds, live_stage)
            print(f'[{player}] round {rounds} done (rc={proc.returncode}, stage={live_stage}, {time.time() - t_start:.1f}s): {summary_note[:180]}',
                  flush=True)
        except Exception as e:
            print(f'[{player}] OpenCode error: {e}', file=sys.stderr, flush=True)
            if proc and proc.poll() is None:
                proc.kill()
            time.sleep(3.0)
        if not stop_evt.is_set():
            stop_evt.wait(1.0)


def collect_session_logs(engine, status, run_dir):
    """Snapshot each active player's SporeKit log into `run_dir/game_logs/<player>.log`."""
    out_dir = os.path.join(run_dir, 'game_logs')
    os.makedirs(out_dir, exist_ok=True)
    collected = {}
    players = []
    engine_players = (getattr(engine, 'players', None) or getattr(engine, 'slots', None)) if engine is not None else None
    if isinstance(engine_players, dict) and engine_players:
        for name, slot in engine_players.items():
            players.append((name, getattr(slot, 'inst', None)))
    else:
        st_players = (status or {}).get('players')
        if isinstance(st_players, dict):
            for name, p in st_players.items():
                if isinstance(p, dict):
                    players.append((name, p.get('inst') or p.get('instance')))
        elif isinstance(st_players, list):
            for p in st_players:
                if isinstance(p, dict):
                    players.append((p.get('player') or 'player', p.get('inst') or p.get('instance')))
    if not players:
        return collected
    tests_dir = os.path.join(HERE, 'tests')
    if tests_dir not in sys.path:
        sys.path.insert(0, tests_dir)
    try:
        import lane as lane_mod
    except Exception:
        return collected
    for name, inst in players:
        if not inst:
            continue
        try:
            src = lane_mod.game_log(int(inst))
        except Exception:
            continue
        if src and os.path.isfile(src):
            dst = os.path.join(out_dir, f'{name}.log')
            try:
                shutil.copy2(src, dst)
                collected[name] = dst
            except OSError:
                pass
    return collected


def write_markdown_report(run_dir, status, anomalies, bugs, actions, llm, elapsed_s,
                          total_actions=None, rounds_info=None, stages_seen=None, quota_ctrl=None,
                          scenario='default', log_audit_md='', visual_audit_md=''):
    os.makedirs(run_dir, exist_ok=True)
    path = os.path.join(run_dir, 'report.md')
    act_total = total_actions if total_actions is not None else len(actions)
    lines = [
        '# SporeCoop AI Playtest Report',
        '',
        f'- Generated: {datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S")}',
        f'- Fixture: `{status.get("fixture") or "attached"}` ({status.get("mode_preset") or "-"})',
        f'- Scenario: `{scenario}`',
        f'- Duration: {elapsed_s:.1f} s ({elapsed_s / 60.0:.1f} min)',
        f'- Players: {len(status.get("players") or [])}',
        f'- Total real player actions executed: **{act_total}**',
        f'- LLM calls (API backend): {llm.calls} (prompt tokens: {llm.prompt_tokens}, completion tokens: {llm.completion_tokens})',
        f'- Engine anomalies detected by Oracle: **{len(anomalies)}**',
        f'- Gameplay/UX bugs reported by AI agents: **{len(bugs)}**',
    ]
    if rounds_info:
        r_str = ', '.join(f'{k}={v}' for k, v in sorted(rounds_info.items()))
        lines.append(f'- Rounds completed: {r_str}')
    if stages_seen:
        lines.append(f'- Stages reached: {", ".join(sorted(stages_seen))}')
    if quota_ctrl is not None and (quota_ctrl.pause_count > 0 or quota_ctrl.paused):
        state_lbl = 'PAUSED (waiting for quota reset)' if quota_ctrl.paused else 'active'
        lines.append(
            f'- Quota pauses: {quota_ctrl.pause_count} (total paused {quota_ctrl.current_paused_total_s() / 60.0:.1f} min, status: {state_lbl})'
        )
    lines.extend(['', '## Confirmed Engine Anomalies (Oracle)', ''])
    if not anomalies:
        lines.append('No engine crashes, faults, freezes, or stuck pauses detected.')
    else:
        for i, a in enumerate(anomalies, 1):
            lines.append(f'### {i}. [{a.get("severity", "P1")}] {a.get("kind")} ({a.get("player")})')
            lines.append(f'- Summary: {a.get("summary")}')
            if a.get('detail'):
                lines.append(f'- Detail:\n```\n{a["detail"]}\n```')
            if a.get('bundle_dir'):
                lines.append(f'- Evidence bundle: `{a["bundle_dir"]}`')
            lines.append('')

    ux_bugs = [b for b in bugs if '[ux]' in (b.get('title') or '').lower()]
    if scenario == 'ux_blind' or ux_bugs:
        lines.extend(['', '## UX Friction & Blind-Tester Findings', ''])
        if not ux_bugs:
            lines.append('No `[UX]` friction items filed by agents.')
        else:
            for b in ux_bugs:
                lines.append(f'- **{b.get("id")} [{b.get("severity")}]** (`{b.get("player")}`) {b.get("title")}: {b.get("actual")}')

    lines.extend(['', '## Player Bug Reports (AI Agents)', ''])
    if not bugs:
        lines.append('No gameplay or UI bugs filed by agents.')
    else:
        for b in bugs:
            lines.append(f'### {b.get("id")} [{b.get("severity")}] {b.get("title")} (`{b.get("player")}`)')
            lines.append(f'- Expected: {b.get("expected")}')
            lines.append(f'- Actual: {b.get("actual")}')
            if b.get('steps'):
                lines.append(f'- Steps: {b.get("steps")}')
            if b.get('bundle_dir'):
                lines.append(f'- Evidence bundle: `{b["bundle_dir"]}`')
            lines.append('')

    if log_audit_md:
        lines.extend(['', '## Paired-Log Post-Mortem Audit', '', log_audit_md.strip(), ''])

    if visual_audit_md:
        lines.extend(['', '## Visual & Frame-Pair Audit', '', visual_audit_md.strip(), ''])

    lines.extend(['', '## Recent Action Timeline (last 50)', ''])
    for act in list(actions)[-50:]:
        lines.append(f'- `{act["ts"]}` **{act["player"]}** `{act["tool"]}`: {act["detail"]}')

    with open(path, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines) + '\n')
    return path


def main(argv=None):
    ap = argparse.ArgumentParser(description='Run 2..4 parallel DeepSeek playtesters against SporeCoop via MCP')
    ap.add_argument('--players', type=int, default=4, choices=[2, 3, 4], help='Number of players (default 4)')
    ap.add_argument('--fixture', default='tribe', help='Fixture save: cell, creature, tribe, civ_npc, space_free')
    ap.add_argument('--mode', default='rivals', choices=['rivals', 'together'], help='Rivals or Together preset')
    ap.add_argument('--focus', default='gameplay', choices=['gameplay', 'balanced', 'ui'],
                    help='Testing focus: gameplay (85%+ real 3D play + editors + batching), balanced, or ui')
    ap.add_argument('--scenario', default='default',
                    choices=['default', 'editors', 'transitions', 'ux_blind', 'guest_core'],
                    help='Targeted stress scenario: default, editors (planners/designs/reconnect), '
                         'transitions (stage advance/votes/reconnect), ux_blind (first-time newcomer UX audit), '
                         'or guest_core (deep live 3D co-op guest gameplay with mid-action verification)')
    ap.add_argument('--minutes', type=float, default=15.0, help='Playtest duration in minutes (default 15; use 240-360 for overnight)')
    ap.add_argument('--steps', type=int, default=0, help='Max rounds/turns per agent (0 = time-limited only)')
    ap.add_argument('--pace', type=float, default=1.5, help='Pause in seconds between turns per agent')
    ap.add_argument('--lane', type=int, default=None, help='SPORE_LANE (1..10)')
    ap.add_argument('--attach', default='', help='Attach to running instances instead of launching, e.g. host=1,guest1=2')
    ap.add_argument('--mcp-url', default='', help='Connect to an external `spore_mcp.py --http` server URL')
    ap.add_argument('--backend', default='api', choices=['api', 'opencode'],
                    help='LLM backend: "api" (direct DeepSeek HTTP API) or "opencode" (OpenCode Go CLI agents)')
    ap.add_argument('--base-url', default=os.environ.get('DEEPSEEK_BASE_URL', 'https://api.deepseek.com/v1'))
    ap.add_argument('--model', default=os.environ.get('DEEPSEEK_MODEL', 'deepseek-chat'),
                    help='Model for --backend api, or override all OpenCode agents (leave empty/default for per-role Go models)')
    ap.add_argument('--audit-model', default=os.environ.get('DEEPSEEK_AUDIT_MODEL', ''),
                    help='Optional model override for the end-of-run DeepSeek paired-log audit (e.g. deepseek-reasoner)')
    ap.add_argument('--no-log-audit', action='store_true',
                    help='Skip the LLM step of the paired-log post-mortem audit (deterministic digest still runs)')
    ap.add_argument('--audit-logs', default='',
                    help='Standalone mode: run paired-log audit on an existing run/logs directory without launching Spore')
    ap.add_argument('--round-timeout', type=float, default=150.0,
                    help='Per-round timeout in seconds for --backend opencode (default 150)')
    ap.add_argument('--quota-probe-minutes', type=float, default=10.0,
                    help='Minutes between recovery probes when a 5-hour/rate limit is hit (default 10; first probe <=5 min)')
    ap.add_argument('--no-extend-on-quota', action='store_true',
                    help='Do NOT extend --minutes deadline while paused for quota recovery')
    ap.add_argument('--api-key', default=os.environ.get('DEEPSEEK_API_KEY', ''))
    ap.add_argument('--netem', default='', help='Optional SPORE_NET profile/spec (e.g. home_asym, players, mobile)')
    ap.add_argument('--guest-fps', type=int, default=0, help='Optional guest FPS cap (e.g. 15 or 20 for asymmetric FPS testing)')
    ap.add_argument('--lang', default='', choices=['', 'en', 'ru', 'hu', 'es', 'zh'],
                    help='Optional UI language applied to all players after session start')
    ap.add_argument('--va-2gb', action='store_true', help='Enable SPORE_VA_2GB=1 (2 GB Windows 32-bit VA ceiling under Wine)')
    ap.add_argument('--mock', action='store_true', help='Use offline MockLLMClient (no API key required)')
    ap.add_argument('--keep-open', action='store_true', help='Do not kill launched game instances on exit')
    args = ap.parse_args(argv)

    if args.audit_logs:
        out_md = os.path.join(os.path.abspath(args.audit_logs), 'log_audit.md') if os.path.isdir(args.audit_logs) else ''
        audit_model = args.audit_model or (args.model if args.backend == 'api' else '')
        _, md = log_audit.audit_directory(
            args.audit_logs, scenario=args.scenario, run_llm=not args.no_log_audit,
            backend=args.backend, api_key=args.api_key, base_url=args.base_url,
            model=audit_model, mock=args.mock, out_md=out_md,
        )
        print(md)
        if out_md:
            print(f'Log audit written to: {out_md}', flush=True)
        return 0

    if args.backend == 'api' and not args.mock and not args.api_key:
        print('Error: set DEEPSEEK_API_KEY env var (or use --backend opencode / --mock)',
              file=sys.stderr)
        return 2

    if args.netem:
        os.environ['SPORE_NET'] = args.netem
    if args.va_2gb:
        os.environ['SPORE_VA_2GB'] = '1'

    llm = MockLLMClient() if (args.mock or args.backend == 'opencode') else DeepSeekClient(
        args.api_key, base_url=args.base_url, model=args.model
    )

    engine = None
    http_srv = None
    launched = False
    mcp_url = args.mcp_url
    if mcp_url:
        client = RemoteMcpClient(mcp_url)
        status = client.call_tool('session_status', {})
        if not status.get('players'):
            if args.attach:
                status = client.call_tool('session_attach', {'instances': spore_mcp.parse_attach_arg(args.attach)})
            else:
                status = client.call_tool('session_start', {
                    'fixture': args.fixture, 'players': args.players, 'mode': args.mode, 'lane': args.lane,
                })
                launched = True
    else:
        engine = spore_mcp.SporeMcpEngine(default_lane=args.lane)
        client = engine
        if args.attach:
            status = engine.session_attach(spore_mcp.parse_attach_arg(args.attach))
        else:
            status = engine.session_start(fixture=args.fixture, players=args.players, mode=args.mode, lane_num=args.lane)
            launched = True
        if args.backend == 'opencode':
            engine.session_locked = True
            http_srv = spore_mcp.make_http_server(engine, '127.0.0.1', 0)
            port = http_srv.server_address[1]
            threading.Thread(target=http_srv.serve_forever, daemon=True).start()
            mcp_url = f'http://127.0.0.1:{port}/mcp'
            print(f'[playtest] internal MCP HTTP server listening at {mcp_url}', flush=True)

    active_players = [p['player'] for p in (status.get('players') or [])]
    if not active_players:
        print('Error: no active players in session:', status, file=sys.stderr)
        return 1

    if engine is not None and (args.lang or args.guest_fps > 0):
        for pname, sl in engine.players.items():
            if args.lang:
                sl.call(f'coop.uistate lang {args.lang}')
            if args.guest_fps > 0 and pname != 'host':
                sl.call(f'frame.target {int(args.guest_fps)}')

    run_dir = status.get('run_dir') or os.path.join(spore_mcp.ROOT, 'out', 'ai-playtest', spore_mcp._utc_stamp())
    os.makedirs(run_dir, exist_ok=True)
    stop_evt = threading.Event()
    t0 = time.time()
    deadline = t0 + max(5.0, args.minutes * 60.0)

    oracle_t = threading.Thread(target=run_oracle_loop, args=(client, stop_evt, 5.0), daemon=True)
    oracle_t.start()

    persona_map = select_personas(args.focus, args.scenario)
    progress_lock = threading.Lock()
    rounds_info = {}
    stages_seen = {_stage_from_fixture(args.fixture)}

    def track_round(pl, rnum, stg):
        with progress_lock:
            rounds_info[pl] = rnum
            if stg and stg not in ('unknown', 'offline'):
                stages_seen.add(stg)

    def get_stage(pl):
        if engine is not None:
            return engine.get_player_stage(pl)
        try:
            st = client.call_tool('session_status', {})
            for entry in (st.get('players') or []):
                if entry.get('player') == pl:
                    return entry.get('stage') or _stage_from_fixture(args.fixture)
        except Exception:
            pass
        return _stage_from_fixture(args.fixture)

    override_model = args.model if (args.model and args.model != 'deepseek-chat') else ''
    probe_model = override_model or OPENCODE_MODELS.get('host', 'opencode-go/deepseek-v4.1-flash')
    probe_fn = None if args.mock else (make_opencode_probe(probe_model) if args.backend == 'opencode' else make_api_probe(llm))
    quota_ctrl = QuotaPauseController(
        client, engine=engine, probe_fn=probe_fn,
        probe_minutes=args.quota_probe_minutes,
        extend_deadline=not args.no_extend_on_quota,
    )

    threads = []
    if args.backend == 'opencode':
        oc_work = os.path.join(run_dir, 'oc-work')
        os.makedirs(oc_work, exist_ok=True)
        oc_cfg = {
            'mcp': {
                'servers': {
                    'sporecoop': {
                        'type': 'remote',
                        'url': mcp_url,
                    }
                }
            }
        }
        with open(os.path.join(oc_work, 'opencode.json'), 'w', encoding='utf-8') as f:
            json.dump(oc_cfg, f, indent=2)
        for p in active_players:
            persona = persona_map.get(p, persona_map['guest1'])
            model = override_model or OPENCODE_MODELS.get(p, 'opencode-go/deepseek-v4.1-flash')
            th = threading.Thread(
                target=run_opencode_agent_loop,
                args=(p, persona, model, oc_work, run_dir, args.fixture, args.mode, stop_evt,
                      args.steps, args.round_timeout, args.focus, get_stage, track_round, quota_ctrl,
                      args.scenario),
                daemon=True,
            )
            th.start()
            threads.append(th)
    else:
        openai_tools = mcp_tools_to_openai(client.tool_definitions())
        for p in active_players:
            persona = persona_map.get(p, persona_map['guest1'])
            th = threading.Thread(
                target=run_agent_loop,
                args=(p, persona, client, llm, openai_tools, args.fixture, args.mode, stop_evt,
                      args.steps, args.pace, quota_ctrl, args.focus, args.scenario),
                daemon=True,
            )
            th.start()
            threads.append(th)

    last_ckpt = t0
    play_budget_s = max(5.0, args.minutes * 60.0)
    try:
        while any(th.is_alive() for th in threads):
            now = time.time()
            active_elapsed = (now - t0) - (quota_ctrl.current_paused_total_s() if quota_ctrl.extend_deadline else 0.0)
            if args.steps <= 0 and active_elapsed >= play_budget_s:
                stop_evt.set()
                break
            # Periodic live report checkpoint every 60s so overnight runs always have an up-to-date report.md
            if engine is not None and (now - last_ckpt) >= 60.0:
                last_ckpt = now
                try:
                    with progress_lock:
                        ri = dict(rounds_info)
                        ss = set(stages_seen)
                    write_markdown_report(
                        run_dir, engine.session_status(), list(engine.anomalies), list(engine.bugs),
                        list(engine.actions), llm, now - t0,
                        total_actions=engine.total_actions, rounds_info=ri, stages_seen=ss,
                        quota_ctrl=quota_ctrl, scenario=args.scenario,
                    )
                except Exception:
                    pass
            time.sleep(0.5)
    except KeyboardInterrupt:
        print('\nStopping playtest (Ctrl+C)...', flush=True)
        stop_evt.set()

    stop_evt.set()
    for th in threads:
        th.join(timeout=15.0)
    oracle_t.join(timeout=5.0)

    if engine is not None:
        engine.session_locked = False
    final_status = client.call_tool('session_status', {})
    anomalies = engine.anomalies if engine is not None else []
    bugs = engine.bugs if engine is not None else []
    actions = engine.actions if engine is not None else []
    total_acts = engine.total_actions if engine is not None else len(actions)
    with progress_lock:
        ri = dict(rounds_info)
        ss = set(stages_seen)

    # Snapshot live host/guest SporeKit logs into run_dir/game_logs/ and run paired-log post-mortem audit
    log_audit_md = ''
    try:
        collect_session_logs(engine, final_status, run_dir)
        audit_model = args.audit_model or (override_model if args.backend == 'opencode' else args.model)
        _, log_audit_md = log_audit.audit_directory(
            run_dir, agent_bugs=bugs, scenario=args.scenario,
            run_llm=not args.no_log_audit, backend=args.backend,
            api_key=args.api_key, base_url=args.base_url,
            model=audit_model, mock=args.mock,
            out_md=os.path.join(run_dir, 'log_audit.md'),
        )
    except Exception as e:
        log_audit_md = f'Paired-log audit error: {e}'

    # Deterministic visual & frame-pair audit (black/frozen frames + Host-vs-Guest contact sheets)
    visual_audit_md = ''
    try:
        vis_res = visual_audit.audit_run_visuals(run_dir, make_sheets=True)
        visual_audit_md = visual_audit.format_visual_markdown(vis_res)
        with open(os.path.join(run_dir, 'visual_audit.md'), 'w', encoding='utf-8') as vf:
            vf.write('# SporeCoop Visual & Frame-Pair Audit\n\n' + visual_audit_md + '\n')
    except Exception as e:
        visual_audit_md = f'Visual audit error: {e}'

    report_path = write_markdown_report(
        run_dir, final_status, anomalies, bugs, actions, llm, time.time() - t0,
        total_actions=total_acts, rounds_info=ri, stages_seen=ss, quota_ctrl=quota_ctrl,
        scenario=args.scenario, log_audit_md=log_audit_md, visual_audit_md=visual_audit_md,
    )
    print(f'\nPlaytest finished. Report written to: {report_path}', flush=True)

    if http_srv is not None:
        http_srv.shutdown()
        http_srv.server_close()
    if launched and not args.keep_open:
        client.call_tool('session_stop', {})
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
