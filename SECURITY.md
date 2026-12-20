# Security

## Reporting a vulnerability

Please do not report a security problem in a public issue. Use GitHub's private vulnerability report
(the repository's **Security** tab > **Report a vulnerability**), or, if that is not available, write to
the maintainer in the [SporeCoop Discord](https://discord.gg/7Yre7u4b8x) and ask for a private channel.
Say which version, what an attacker can do and how to reproduce it. A fix goes into the next release and
the report is answered there.

SporeCoop is a hobby project without a bounty. Supported: the newest release only.

## What the files are and what they do

Every release is built by GitHub Actions from the tag ([workflow](.github/workflows/build.yml)); no binary
is uploaded by hand. Source of each file:

| File | Where it goes | What it does | Source |
|---|---|---|---|
| `SporeCoopSetup.exe` | anywhere (it is not installed) | Finds the game, downloads the newest release from this repository's GitHub releases (or uses the `.pack` next to it), checks it against `SHA256SUMS.txt`, installs, updates and removes SporeCoop. Asks for administrator rights only when Windows refuses to write into the game folder. | [`installer/`](installer/), [`updater/`](updater/) |
| `steam_api.dll` (shipped as `steam_api.sporekit.dll`) | `SporebinEP1`; the game's own file is kept as `steam_api_orig.dll` | The loader: forwards every Steam API call to `steam_api_orig.dll`, then loads `sporekit.dll`. Without `sporekit.dll` the game starts unmodded. | [`loader/`](loader/) |
| `sporekit.dll` | `SporebinEP1` | SporeKit, the mod framework: finds game functions by name for the exact game build, hooks them (MinHook), the console, crash and hang logs. | [`sporekit/`](sporekit/), [`third_party/minhook/`](third_party/minhook/) |
| `mods\coop.dll` | `SporebinEP1\mods` | The co-op mod. Network: UDP to the players you host or join (port 47810), LAN discovery on the local network, one HTTPS request to `api.github.com` per start for the update check (`[update] check=0` in `mods\coop.ini` turns it off). | [`mods/coop/`](mods/coop/) |
| `mods\sporekit\symbols\*.sym`, `mods\*.ini`, `Data\SporeCoop.package` | game folder | Text files with function addresses, settings, the menu icon. | [`data/`](data/) |
| `install.bat`, `uninstall.bat` | `SporebinEP1` | The manual install and uninstall: plain batch files. | [`installer/`](installer/) |

SporeCoop reads and writes only the game folder, the game's own save folder (a guest's copy of the host's
world goes into a new save slot) and its logs (`SporebinEP1\mods\logs`). It collects no data; a report
(**Report a problem**) is a zip file on your disk that you send yourself.

## Antivirus warnings and verifying a release

Antivirus heuristics flag mods like this one (a replaced `steam_api.dll`, code hooks, downloads, unsigned
files). How to check that your files are exactly the released ones (`SHA256SUMS.txt`, signed build
provenance with `gh attestation verify <file> --repo WoodyWizard/SporeCoop`, the version information,
rebuilding from source) and how to install without the setup:
[docs/INSTALL.md, Antivirus warnings and verifying a release](docs/INSTALL.md#install-antivirus).

## Code signing policy

Free code signing provided by [SignPath.io](https://signpath.io/), certificate by [SignPath Foundation](https://signpath.org/).

- **Team roles:**
  - **Committers and reviewers:** [WoodyWizard](https://github.com/WoodyWizard) (repository owner and maintainer)
  - **Approvers:** [WoodyWizard](https://github.com/WoodyWizard) (repository owner and maintainer)
- **Access & review controls:** Multi-factor authentication (MFA) is required for GitHub and SignPath accounts with commit, review, or signing approval privileges. External pull requests are reviewed and merged exclusively by the maintainer; external contributors cannot merge code or approve signing requests.
- **Automated verifiable builds:** All release binaries (`SporeCoopSetup.exe`, `steam_api.sporekit.dll`, `sporekit.dll`, `mods/coop.dll`) are compiled exclusively from tagged commits in this public repository by [GitHub Actions](.github/workflows/build.yml) with uniform PE metadata (`ProductName: SporeCoop`, matching `ProductVersion` across every binary in each release), `SHA256SUMS.txt`, and GitHub build provenance attestations.
- **Prior releases:** Releases published prior to SignPath Foundation onboarding are unsigned and remain verifiable via `SHA256SUMS.txt` and `gh attestation verify <file> --repo WoodyWizard/SporeCoop`.

## Privacy policy

This program will not transfer any information to other networked systems unless specifically requested by the user or the person installing or operating it.

- **No telemetry or analytics:** SporeCoop does not collect, store, or transmit usage analytics, telemetry, hardware identifiers, or personal data.
- **User-initiated multiplayer networking:** When the user chooses to host or join a co-op session, SporeCoop sends peer-to-peer UDP gameplay packets (default UDP port `47810`) only to the peers in that session and optionally broadcasts LAN discovery packets on the local network.
- **Release downloads & update checks:** Running `SporeCoopSetup.exe` or clicking **Update** in-game downloads release files directly from GitHub Releases (`github.com/WoodyWizard/SporeCoop/releases`) and verifies them against `SHA256SUMS.txt`. On game start, the mod performs one read-only HTTPS GET request to `api.github.com/repos/WoodyWizard/SporeCoop/releases/latest` solely to check whether a newer release exists (no user data is sent; set `[update] check=0` in `mods\coop.ini` to disable automatic update checks). Standard HTTP requests to GitHub are subject to the [GitHub Privacy Statement](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement).
- **Local-only diagnostics:** Using **Report a problem** creates a local `.zip` file on the user's disk and never uploads anything automatically.

## Support

If SporeCoop is useful to you: [Buy Me a Coffee](https://buymeacoffee.com/chamomilewoods).
