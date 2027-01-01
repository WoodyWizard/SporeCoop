// The text side of the notification panels and of the co-op window's chat (portable:
// tests/text_tests.cpp). BUG-0129: lines were cut by bytes (a Cyrillic message got half the room,
// a CJK one ended inside a character) and the panel kind was guessed from English words in it.
#pragma once

#include <initializer_list>
#include <string>
#include <vector>

#include "net/utf8.h"
#include "tooltip_wrap.h"

namespace notify_text {

inline bool g_fix = true; // false: the byte-based wrap and the old guesses (text_tests --old)

// one line of text that fits `cols` letter cells; s is cut at a space when one is in the right
// half of the line, else between two characters. The rest of s is returned in `rest`.
inline std::string take_line(const std::string& s, size_t cols, std::string& rest)
{
    size_t i = 0, used = 0, space = std::string::npos;
    while (i < s.size()) {
        size_t at = i;
        uint32_t cp = utf8::next(s, i);
        size_t w = utf8::wide(cp) ? 2 : 1;
        if (used + w > cols) {
            size_t cut = space != std::string::npos && (size_t)utf8::columns(s.substr(0, space)) >= cols / 2 ? space : at;
            rest = s.substr(cut + (cut < s.size() && s[cut] == ' ' ? 1 : 0));
            return s.substr(0, cut);
        }
        if (cp == ' ')
            space = at;
        used += w;
    }
    rest.clear();
    return s;
}

// s wrapped into lines of `cols` letter cells; at most max_lines (0 = any), the last one ends in
// "..." when text is left out
inline std::vector<std::string> wrap(const std::string& s, size_t cols, size_t max_lines = 0)
{
    std::vector<std::string> out;
    std::string left = s;
    while (!left.empty()) {
        if (max_lines && out.size() + 1 == max_lines && (size_t)utf8::columns(left) > cols) {
            std::string rest;
            out.push_back(take_line(left, cols - 3, rest) + "...");
            return out;
        }
        std::string rest;
        out.push_back(take_line(left, cols, rest));
        left.swap(rest);
    }
    if (out.empty())
        out.push_back("");
    return out;
}

// The unified Cosmic Glass dock card: 400 px wide minus 38 px left accent/icon, 10 px right pad,
// and 22 px UTFWin label margin slack = 330 px wrap budget.
// Pixel-aware wrapping uses measured Spore dialog font glyph advances (tooltip_wrap.h) so wide uppercase and
// Cyrillic lines never overflow past the toast card or the right screen edge.
constexpr float kLinePx = 330.f;
constexpr size_t kLine = 42;
constexpr int kMaxLines = 3; // BUG-1694: allow up to 3 lines with adaptive toast card height

inline float card_height_px(size_t line_count)
{
    if (line_count <= 1)
        return 36.f;
    if (line_count == 2)
        return 52.f;
    return 68.f;
}

inline float text_width_px(const std::string& s)
{
    return g_fix ? tooltip_wrap::measure(s) + 30.f : (float)s.size() * 9.3f + 30.f;
}

inline std::vector<std::string> lines_of(const std::string& s, float max_px = kLinePx)
{
    if (g_fix) {
        auto out = tooltip_wrap::wrap(s, max_px, kMaxLines);
        if (out.empty())
            out.push_back("");
        return out;
    }
    // the code before BUG-0129: bytes
    if (s.size() <= kLine)
        return {s};
    size_t cut = s.rfind(' ', kLine);
    if (cut == std::string::npos || cut < kLine / 2)
        cut = kLine;
    std::string a = s.substr(0, cut), b = s.substr(cut + (s[cut] == ' ' ? 1 : 0));
    if (b.size() > kLine)
        b = b.substr(0, kLine - 3) + "...";
    return {a, b};
}

// The kind of a notice without one given by its code (system texts of the mod, in all 5 supported
// languages: EN/RU/HU/ES/ZH; BUG-1799 DESIGN-14): the panel colour, icon and time. Player chat always
// has its kind given ("chat") and is never guessed.
inline const char* kind_of(const std::string& s)
{
    auto has = [&](const char* w) { return s.find(w) != std::string::npos; };
    auto any = [&](std::initializer_list<const char*> ws) {
        for (const char* w : ws)
            if (has(w))
                return true;
        return false;
    };
    if (has("knocked out") || has("lost") || has("under attack") || has("failed") ||
        has("running out of memory") || has("Мало памяти"))
        return "danger";
    if (g_fix && any({"not revived", "You are down", "declared war", "now at war", "wiped out", "Warning:",
                      "cannot advance", "cannot open the editor",
                      // RU
                      "не хватает памяти", "в нокауте", "без сознания", "не успели оживить", "под атакой",
                      "атакует вас", "объявляет войну", "началась война", "уничтожено", "Не удалось",
                      "Ошибка", "Внимание:", "Нельзя перейти", "Нельзя открыть",
                      // HU
                      "kifogy a memóriából", "kiütve", "Földre kerültél", "nem lett időben újraélesztve",
                      "támadás alatt", "hadat üzent", "kitört a háború", "megsemmisült", "sikertelen",
                      "Nem sikerült", "Figyelem:",
                      // ES
                      "sin memoria", "inconsciente", "derribado", "no fue revivido", "bajo ataque",
                      "declaró la guerra", "ahora en guerra", "aniquilada", "No se pudo", "Aviso:",
                      // ZH
                      "内存即将耗尽", "已昏迷", "已倒地", "你已倒下", "未能及时被复活", "遭到攻击",
                      "宣战", "现在开战", "被全灭", "失败", "无法", "警告:"}))
        return "danger";
    if (has("revived") || has("saved") || has("respawned") || has("evolved"))
        return "good";
    if (g_fix && any({"are now allies", "signed peace", "recovered", "Recruited", "back on your feet",
                      // RU
                      "оживил", "сохранён", "сохранен", "возродил", "эволюционировал", "теперь союзники",
                      "заключили мир", "пришёл в себя", "Принят в вашу стаю", "снова на ногах",
                      // HU
                      "újraéleszt", "mentve", "újraéled", "fejlődött", "mostantól szövetségesek",
                      "békét köt", "felépült", "Felvéve", "Újra talpon",
                      // ES
                      "revivió", "reanim", "guardado", "reapareció", "reaparecida", "evolucionó",
                      "ahora son aliados", "firmaron la paz", "recuperado", "Reclutado", "vuelto a ponerte en pie",
                      // ZH
                      "复活了", "已保存", "已重生", "以小体型重生", "现在是盟友", "签署了和平",
                      "恢复行动", "已招募", "重新站起来"}))
        return "good";
    if (has(" left") || has("disconnected") || has("timeout") || has("closed"))
        return "leave";
    if (g_fix && any({"Disconnected",
                      // RU
                      " вышел", " покинул", "отключ", "Отключ", "таймаут", "закрыт",
                      // HU
                      " kilépett", "szétkapcsol", "Szétkapcsol", "időtúllépés", "bezár",
                      // ES
                      " salió", "desconect", "Desconect", "tiempo agotado", "cerrad",
                      // ZH
                      " 离开", "已断开", "超时", "已关闭"}))
        return "leave";
    if (has("joined") || has("appeared") || has("connected") || has("hosting"))
        return "join";
    if (g_fix && any({"Connected", "Hosting",
                      // RU
                      " вошёл", "присоединил", "появил", "подключ", "Подключ", "Сервер запущен", "сервер на UDP",
                      // HU
                      "csatlakoz", "Csatlakoz", "megjelent", "Szerver indítva", "szerver az UDP",
                      // ES
                      "se unió", "apareció", "conectado", "Conectado", "alojando", "Alojando",
                      // ZH
                      "加入了", "出现了", "已连接", "正在端口托管", "正在 UDP 端口托管"}))
        return "join";
    if (has("evolve") || has("ready") || has("vote"))
        return "vote";
    if (g_fix && any({"Vote", "superweapon", "wants to move on", "wants to edit", "wants to change the tribe's outfit",
                      "waiting for other players", "Waiting for teammates", "proposed an alliance",
                      "proposed peace", "Draft started",
                      // RU
                      "эволюц", "готов", "голос", "Голос", "супероружие", "хочет перейти", "хочет открыть редактор",
                      "хочет изменить снаряжение", "ждём остальных игроков", "Ждём, пока напарники",
                      "предлагает вам союз", "предлагает вам мир", "Драфт начался",
                      // HU
                      "fejlőd", "kész", "Kész", "szavaz", "Szavaz", "szuperfegyver", "tovább akar lépni",
                      "meg akarja változtatni a törzs", "várakozás a többi játékosra", "Várakozás a csapattársakra",
                      "szövetséget ajánlott", "békét ajánlott", "Draft elindult",
                      // ES
                      "evolucion", "listo", "votac", "Votac", "superarma", "quiere pasar", "te propuso",
                      "quiere cambiar el atuendo", "esperando a los demás jugadores", "Esperando a que los compañeros",
                      "Comenzó el draft",
                      // ZH
                      "准备就绪", "投票", "超级武器", "想进入", "想进行进化", "想更换部落装扮",
                      "等待其他玩家", "等待队友进入生物阶段", "提议结盟",
                      "提议和平", "选秀开始"}))
        return "vote";
    if (!g_fix && has(": ")) // system lines with a colon were styled as chat (BUG-0129)
        return "chat";
    return "info";
}

// Transient routine notice families that coalesce in-place instead of stacking duplicate cards.
// Critical notices (chat, danger, vote, social_prompt) and joins/leaves/revives never coalesce.
inline std::string replace_group(const std::string& s, const std::string& kind)
{
    if (kind == "chat" || kind == "danger" || kind == "vote" || kind == "social_prompt")
        return {};
    auto has = [&](const char* w) { return s.find(w) != std::string::npos; };
    auto any = [&](std::initializer_list<const char*> ws) {
        for (const char* w : ws)
            if (has(w))
                return true;
        return false;
    };
    if (any({"Autosave completed", "Автосохранение выполнено", "Automatikus mentés kész",
             "Autoguardado completado", "自动保存完成"}))
        return "autosave";
    if ((!s.empty() && s[0] == '+' &&
         any({" DNA", " ДНК", " DNS", " ADN", " food", " еды", " étel", " comida", " 食物"})) ||
        any({"Queued DNA credited:", "DNA your partners earned meanwhile:",
             "Начислена накопленная ДНК:", "ДНК, заработанная напарниками",
             "Függőben lévő DNS", "ADN acumulado acreditado:", "已补发累计 DNA"}))
        return "dna";
    if (any({" (shared)", " (общее)", " (общая)", " (общий)", " (közös)", " (compartid", " (共享)"}) &&
        any({"earned ", "spent ", "заработал", "потратил", "keresett", "költött",
             "ganó", "gastó", "获得了", "花费了"}))
        return "resource";
    if (any({"(host) ", "(хост) ", "(szerver) ", "(anfitrión) ", "(房主)",
             "paused the game", "приостановил игру", "szüneteltette", "pausó el juego", "暂停了游戏",
             "opened City Planner", "открыл редактор города", "megnyitotta a Várostervezőt",
             "abrió el Editor de ciudad", "打开了城市规划器",
             "'s game stands:", "игра на паузе:", "игра ждёт", "játéka áll:",
             "juego está detenido:", "的游戏暂停:"}))
        return "host_busy";
    if (any({"unlocked part:", "unlocked parts:", "открыл часть:", "открыл части:",
             "feloldott egy részt:", "feloldott részeket:", "desbloqueó pieza:", "desbloqueó piezas:",
             "解锁了部件:", "found a new ", "нашёл новую ", "нашел новую ", " talált új ",
             "encontró una nueva ", "发现了新",
             "new parts", "new cell parts", "новые части", "новых частей",
             "új rész", "nuevas piezas", "新部件"}))
        return "parts";
    if (any({"pincer attack:", "duet:", "Move closer to socialize",
             "клещи:", "дуэт:", "Подойдите ближе", "harapófogó:", "duett:",
             "Menj közelebb", "ataque en pinza:", "dúo:", "Acércate para socializar",
             "夹击:", "二重奏:", "靠近以进行社交"}))
        return "combat_tip";
    if (any({"Your evolution bar is full", "Your bar is full:",
             "Ваша шкала эволюции заполнена", "Ваша шкала заполнена:",
             "A fejlődési sávod megtelt", "A sávod megtelt:",
             "Tu barra de evolución está llena", "Tu barra está llena:",
             "你的进化条已满", "你的进度条已满:"}))
        return "own_progress";
    return {};
}

inline bool expired(const std::string& kind, bool can_answer, double age = 0., double lifetime = 0.)
{
    return age > lifetime || (!can_answer && kind == "social_prompt");
}

inline double life_of(const std::string& kind, const std::string& group = "")
{
    if (kind == "danger" || kind == "vote")
        return 10.0;
    if (kind == "chat")
        return 7.0;
    if (group == "autosave" || group == "combat_tip")
        return 3.8;
    if (group == "dna" || group == "resource" || group == "parts")
        return 4.5;
    return 5.0;
}

} // namespace notify_text
