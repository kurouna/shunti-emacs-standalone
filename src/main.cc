// shunti_emacs_helper: a mozc_emacs_helper compatible process with the shuntelligence engine linked in.
//
// Speaks the stdin/stdout S-expression protocol of Mozc's unix/emacs/mozc_emacs_helper (as
// kurouna/mozc-emacs-standalone does), so that mozc.el and elecxzy use it as they use Mozc's helper.
// Composition (romaji, live candidates, segments, learning) is shunti IME's own state machine
// (desktop/core Composer, shared by its TSF and Fcitx5 front ends); this file only translates keys in
// and the Composer's view out.
//
//   (EVENT_ID CreateSession)
//   (EVENT_ID DeleteSession SESSION_ID)
//   (EVENT_ID SendKey SESSION_ID KEY [MODIFIER...])
//   (EVENT_ID SendCommand SESSION_ID convert-reverse "TEXT")
//   (EVENT_ID SendCommand SESSION_ID undo)
//   (EVENT_ID SendCommand SESSION_ID set-context "TEXT")     ; not in Mozc: the text left of the cursor
//
// Settings come from <profile_dir>\settings.json (the keys of shunti IME's settings.json that make sense
// here, listed in the greeting as (settings . (KEY...))).  The file is looked at before a key whenever
// nothing is composing, so a change takes effect without a restart; the protocol itself has no setting.
//
// The dictionary and the model are read from the exe's own directory.  Learning and the user
// dictionary live in --profile_dir (default %APPDATA%\shunti-emacs-standalone).

#include <windows.h>
#include <shellapi.h>

#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "composer.h"
#include "converter.h"
#include "engine.h"
#include "json.h"
#include "settings.h"
#include "sexp.h"
#include "store.h"
#include "text.h"

#ifndef SHUNTI_EMACS_VERSION
#define SHUNTI_EMACS_VERSION "dev"  // build.ps1 -Version sets it
#endif

namespace fs = std::filesystem;
using shunti::u16;

namespace shunti_emacs {
namespace {

constexpr const wchar_t* kLexFile = L"kkc_lex_clean.bin";
constexpr const wchar_t* kVariantsFile = L"kkc_variants_clean.tsv";
constexpr const wchar_t* kModelPrefix = L"shuntelligence-open-";
// The most of the text before the cursor that set-context keeps, in code points.
constexpr size_t kMaxContextChars = 256;

// ---------------------------------------------------------------- text

// Code points in s[0, n) (n in UTF-16 units).  mozc.el and elecxzy count positions in code points.
int CodePoints(const u16& s, size_t n) {
    n = std::min(n, s.size());
    int count = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] >= 0xDC00 && s[i] <= 0xDFFF && i > 0 && s[i - 1] >= 0xD800 && s[i - 1] <= 0xDBFF) continue;
        count++;
    }
    return count;
}
int CodePoints(const u16& s) { return CodePoints(s, s.size()); }

// The last max_chars code points of s; a surrogate pair counts once and is never split.
u16 LastCodePoints(const u16& s, size_t max_chars) {
    size_t start = s.size(), count = 0;
    while (start > 0 && count < max_chars) {
        --start;
        if (start > 0 && s[start] >= 0xDC00 && s[start] <= 0xDFFF && s[start - 1] >= 0xD800 && s[start - 1] <= 0xDBFF) --start;
        count++;
    }
    return s.substr(start);
}
std::string Q(const u16& s) { return QuoteString(shunti::to_utf8(s)); }

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// ---------------------------------------------------------------- files

// Maps a file read-only for the life of the process (the engine keeps pointing into it).
const void* MapFile(const fs::path& p, size_t& size) {
    HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return nullptr;
    LARGE_INTEGER li{};
    const void* view = nullptr;
    if (GetFileSizeEx(f, &li) && li.QuadPart > 0) {
        if (HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr)) {
            view = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
            CloseHandle(m);  // the view keeps the mapping alive
            if (view) size = size_t(li.QuadPart);
        }
    }
    CloseHandle(f);
    return view;
}

bool ReadFile(const fs::path& p, std::string& out) {
    size_t n = 0;
    const void* v = MapFile(p, n);
    if (!v) return false;
    out.assign(static_cast<const char*>(v), n);
    UnmapViewOfFile(v);
    return true;
}

fs::path ExeDir() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), DWORD(buf.size()));
        if (n == 0) return fs::path();
        if (n < buf.size()) { buf.resize(n); break; }
        buf.resize(buf.size() * 2);
    }
    return fs::path(buf).parent_path();
}

bool IsAbsolutePath(const std::wstring& p) {
    auto sep = [](wchar_t c) { return c == L'\\' || c == L'/'; };
    return (p.size() >= 3 && iswalpha(p[0]) && p[1] == L':' && sep(p[2])) || (p.size() >= 2 && sep(p[0]) && sep(p[1]));
}

// ---------------------------------------------------------------- engine

struct Engine {
    shunti::Converter conv;
    std::unique_ptr<shunti::Learning> learning;
    std::unique_ptr<shunti::UserDict> dict;
    std::unique_ptr<shunti::StyleLog> style;
    std::string model;  // S9, XS6, ...
};

// The model next to the exe: shuntelligence-open-<NAME>.bin (the build stages exactly one).
fs::path FindModel(const fs::path& dir, std::string& name) {
    std::error_code ec;
    std::vector<fs::path> found;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec)) continue;  // a folder of that name is not a model
        const std::wstring f = e.path().filename().wstring();
        if (f.rfind(kModelPrefix, 0) == 0 && e.path().extension() == L".bin") found.push_back(e.path());
    }
    if (found.empty()) return fs::path();
    std::sort(found.begin(), found.end());
    // Prefer S9 (the upstream default) when several were left there by hand.
    for (const auto& p : found)
        if (p.filename() == L"shuntelligence-open-S9.bin") found.front() = p;
    const std::wstring stem = found.front().stem().wstring();
    name = WideToUtf8(stem.substr(wcslen(kModelPrefix)));
    return found.front();
}

void OpenEngine(Engine& engine, const fs::path& data_dir, const fs::path& profile) {
    size_t lex_size = 0, model_size = 0;
    const void* lex = MapFile(data_dir / kLexFile, lex_size);
    if (!lex) ErrorExit(kErrFileError, "Cannot read the dictionary: " + WideToUtf8((data_dir / kLexFile).wstring()));
    const fs::path model_path = FindModel(data_dir, engine.model);
    if (model_path.empty()) ErrorExit(kErrFileError, "No shuntelligence-open-*.bin model next to the helper");
    const void* model = MapFile(model_path, model_size);
    if (!model) ErrorExit(kErrFileError, "Cannot read the model: " + WideToUtf8(model_path.wstring()));
    // S9, M5 and XS6 learned the latin edges as mid2 (upstream README); PureXS2 ignores it.
    engine.conv.set_latin_mid2(true);
    engine.conv.set_suggest(true);  // suggestions go into the candidates with a note, as on Linux
    if (!engine.conv.open(lex, lex_size, model, model_size, 2)) ErrorExit(kErrFileError, "The engine cannot open the dictionary and the model");
    std::string tsv;
    if (ReadFile(data_dir / kVariantsFile, tsv)) engine.conv.set_variants(tsv);
    engine.learning = std::make_unique<shunti::Learning>(profile / L"learned.json");
    engine.dict = std::make_unique<shunti::UserDict>(profile / L"userdict.json");
    engine.style = std::make_unique<shunti::StyleLog>(profile / L"style.json");
}

// ---------------------------------------------------------------- settings

// The keys of settings.json this helper reads, as the greeting lists them.  Each has the engine's type and
// default (shunti::Settings) and is clamped as the engine's load_settings does.  Left out: what needs a
// window, a timer (live_wait) or a file of its own (ai_learn), the Windows key handling, and rephrase /
// proofread (the helper does not load their tables, so they would change nothing).
constexpr const char* kSettingKeys[] = {
    "space_fullwidth", "punct", "digits_fullwidth", "numpad", "half_symbols", "live", "live_display",
    "live_commit", "punct_commit", "caps_alpha", "latin_auto", "typo_fix", "typo_level", "page_size",
};

struct Settings {
    bool space_fullwidth, digits_fullwidth, live, live_display, live_commit, punct_commit, caps_alpha, latin_auto, typo_fix;
    int punct, numpad, typo_level, page_size;
    std::string half_symbols;
    Settings() {
        const shunti::Settings d;
        space_fullwidth = d.space_fullwidth;
        digits_fullwidth = d.digits_fullwidth;
        live = d.live;
        live_display = d.live_display;
        live_commit = d.live_commit;
        punct_commit = d.punct_commit;
        caps_alpha = d.caps_alpha;
        latin_auto = d.latin_auto;
        typo_fix = d.typo_fix;
        punct = d.punct;
        numpad = d.numpad;
        typo_level = d.typo_level;
        page_size = d.page_size;
        half_symbols = d.half_symbols;
    }
};

// Reads the keys above from a JSON object; a key that is missing or of another type keeps its default.
// An empty (or blank) file is {}, as elecxzy reads it.  False when the text is not a JSON object.
bool ParseSettings(std::string text, Settings& out) {
    if (text.size() >= 3 && text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);  // a BOM (Notepad)
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) {
        out = Settings();
        return true;
    }
    shunti::json::Value v;
    if (!shunti::json::Parser(text).parse(v) || v.type != shunti::json::Value::Object) return false;
    Settings s;
    auto boolean = [&](const char* k, bool& o) {
        const shunti::json::Value* x = v.get(k);
        if (x && x->type == shunti::json::Value::Bool) o = x->b;
    };
    // Clamped while still a double: casting one out of int's range is undefined.
    auto number = [&](const char* k, int& o, int lo, int hi) {
        const shunti::json::Value* x = v.get(k);
        if (x && x->type == shunti::json::Value::Number && x->num == x->num) o = int(std::clamp(x->num, double(lo), double(hi)));
    };
    boolean("space_fullwidth", s.space_fullwidth);
    boolean("digits_fullwidth", s.digits_fullwidth);
    boolean("live", s.live);
    boolean("live_display", s.live_display);
    boolean("live_commit", s.live_commit);
    boolean("punct_commit", s.punct_commit);
    boolean("caps_alpha", s.caps_alpha);
    boolean("latin_auto", s.latin_auto);
    boolean("typo_fix", s.typo_fix);
    // punct: the engine keeps the low two bits of any number
    if (const shunti::json::Value* x = v.get("punct"); x && x->type == shunti::json::Value::Number && x->num == x->num)
        s.punct = int(int64_t(std::clamp(x->num, -1e15, 1e15)) & 3);
    number("numpad", s.numpad, 0, 2);
    number("typo_level", s.typo_level, 0, 2);
    number("page_size", s.page_size, 5, 9);
    if (const shunti::json::Value* x = v.get("half_symbols"); x && x->type == shunti::json::Value::String) s.half_symbols = x->str;
    out = s;
    return true;
}

// <profile_dir>\settings.json, looked at again whenever its time or size changes.  Unlike the engine's
// SettingsFile, a deleted file means the defaults again, and a file that cannot be read or parsed is left as
// it is (never renamed aside) while the last values stay: a writer that is half way through comes back right.
class SettingsWatch {
public:
    explicit SettingsWatch(fs::path p) : path_(std::move(p)) {}

    // Reads the file again if it changed.  generation() goes up whenever the values do.
    void Refresh() {
        // Attributes only: no data access, so no sharing conflict with a writer and nothing for a scanner to scan.
        HANDLE f = Open(FILE_READ_ATTRIBUTES);
        if (f == INVALID_HANDLE_VALUE) {
            // Only a missing file means the defaults.  Anything else (a scanner, a writer holding the file, a
            // file pending deletion) keeps the last values and is tried again before the next key.
            const DWORD e = GetLastError();
            if ((e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) && exists_) {
                exists_ = false;
                Set(Settings());
            }
            return;
        }
        Stamp now;
        const bool ok = StampOf(f, now);
        CloseHandle(f);
        if (!ok || (exists_ && now == stamp_)) return;
        std::string text;
        Stamp read;
        if (now.size > kMaxSize || !Read(text, read)) return;  // locked or being replaced: try again before the next key
        exists_ = true;
        stamp_ = read;
        Settings s;
        if (ParseSettings(text, s)) Set(s);  // broken: keep the last values until the file changes again
    }

    const Settings& get() const { return values_; }
    uint64_t generation() const { return generation_; }

private:
    static constexpr uint64_t kMaxSize = 1 << 20;

    // Which file is there and how it was last written.  File times move in clock ticks (about 15.6 ms), so two
    // writes of the same size in one tick look alike; a writer that renames a new file over this one (elecxzy)
    // still changes the file index.
    struct Stamp {
        DWORD volume = 0;
        uint64_t index = 0, time = 0, size = 0;
        bool operator==(const Stamp& o) const { return volume == o.volume && index == o.index && time == o.time && size == o.size; }
    };

    static bool StampOf(HANDLE f, Stamp& s) {
        BY_HANDLE_FILE_INFORMATION i{};
        if (!GetFileInformationByHandle(f, &i)) return false;
        s.volume = i.dwVolumeSerialNumber;
        s.index = (uint64_t(i.nFileIndexHigh) << 32) | i.nFileIndexLow;
        s.time = (uint64_t(i.ftLastWriteTime.dwHighDateTime) << 32) | i.ftLastWriteTime.dwLowDateTime;
        s.size = (uint64_t(i.nFileSizeHigh) << 32) | i.nFileSizeLow;
        return true;
    }

    // Shares delete and write, so a writer can rename a new file over this one while it is open.
    HANDLE Open(DWORD access) const {
        return CreateFileW(path_.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    }

    // The text and the stamp of the same open file, so a replacement in between is seen at the next key.
    bool Read(std::string& out, Stamp& stamp) const {
        HANDLE f = Open(GENERIC_READ);
        if (f == INVALID_HANDLE_VALUE) return false;
        bool ok = StampOf(f, stamp) && stamp.size <= kMaxSize;
        out.clear();
        char buf[4096];
        while (ok) {
            DWORD n = 0;
            if (!::ReadFile(f, buf, sizeof buf, &n, nullptr)) { ok = false; break; }
            if (n == 0) break;
            out.append(buf, n);
            if (out.size() > kMaxSize) { ok = false; break; }
        }
        CloseHandle(f);
        return ok;
    }

    void Set(const Settings& s) {
        values_ = s;
        generation_++;
    }

    fs::path path_;
    bool exists_ = false;
    Stamp stamp_;
    Settings values_;
    uint64_t generation_ = 0;
};

// ---------------------------------------------------------------- keys

struct KeyInput {
    enum class Kind { Char, Special, Undefined } kind = Kind::Undefined;
    char16_t ch = 0;      // Kind::Char
    std::string name;     // Kind::Special
    bool ctrl = false, alt = false, shift = false;
};

bool IsModifier(const std::string& s) {
    return s == "ctrl" || s == "control" || s == "alt" || s == "meta" || s == "shift" || s == "super" || s == "hyper" || s == "caps";
}

// The arguments of SendKey after the session id, as Mozc's KeyParser reads them: one key (a char code
// 0..255 or a symbol) and modifiers.  A key string literal (mozc.el's kana keymap) is ignored: this helper
// takes romaji only, as its greeting says.
KeyInput ParseKeys(const std::vector<std::string>& tokens, size_t begin, size_t end) {
    KeyInput k;
    int keys = 0;
    for (size_t i = begin; i < end; i++) {
        const std::string& t = tokens[i];
        if (t[0] >= '0' && t[0] <= '9') {
            char* e = nullptr;
            const unsigned long code = std::strtoul(t.c_str(), &e, 10);
            if (*e != '\0' || code > 255) ErrorExit(kErrWrongTypeArgument, "Wrong character code");
            k.kind = KeyInput::Kind::Char;
            k.ch = char16_t(code);
            keys++;
        } else if (t[0] == '\"') {
            std::string s;
            if (!UnquoteString(t, &s)) ErrorExit(kErrWrongTypeArgument, "Wrong key string literal");
        } else if (IsModifier(t)) {
            if (t == "ctrl" || t == "control") k.ctrl = true;
            else if (t == "alt" || t == "meta") k.alt = true;
            else if (t == "shift") k.shift = true;
        } else {
            k.kind = KeyInput::Kind::Special;
            k.name = t;
            keys++;
        }
    }
    if (keys != 1) k.kind = KeyInput::Kind::Undefined;
    // Control characters as char codes (a terminal Emacs sends RET as 13).
    if (k.kind == KeyInput::Kind::Char) {
        switch (k.ch) {
            case 13: case 10: k.kind = KeyInput::Kind::Special; k.name = "enter"; break;
            case 9: k.kind = KeyInput::Kind::Special; k.name = "tab"; break;
            case 8: case 127: k.kind = KeyInput::Kind::Special; k.name = "backspace"; break;
            case 27: k.kind = KeyInput::Kind::Special; k.name = "escape"; break;
            case 32: k.kind = KeyInput::Kind::Special; k.name = "space"; break;
            default: if (k.ch < 32) k.kind = KeyInput::Kind::Undefined; break;
        }
    }
    return k;
}

// Special key names Mozc's KeyParser knows, as Composer keys.  Returns false for keys the Composer has no
// use for (they are consumed while composing and passed through otherwise).
bool SpecialToKey(const std::string& n, shunti::KeyEvent& ev) {
    using shunti::Key;
    static const std::map<std::string, Key> kKeys = {
        {"space", Key::Space}, {"enter", Key::Enter}, {"return", Key::Enter}, {"backspace", Key::Backspace},
        {"bs", Key::Backspace}, {"delete", Key::Delete}, {"del", Key::Delete}, {"escape", Key::Escape},
        {"esc", Key::Escape}, {"left", Key::Left}, {"right", Key::Right}, {"up", Key::Up}, {"down", Key::Down},
        {"home", Key::Home}, {"end", Key::End}, {"tab", Key::Tab}, {"pageup", Key::PageUp}, {"pagedown", Key::PageDown},
        {"f6", Key::F6}, {"f7", Key::F7}, {"f8", Key::F8}, {"f9", Key::F9}, {"f10", Key::F10},
        {"henkan", Key::Henkan}, {"muhenkan", Key::Muhenkan}, {"katakana", Key::F7},
    };
    static const std::map<std::string, char16_t> kNumpad = {
        {"numpad0", u'0'}, {"numpad1", u'1'}, {"numpad2", u'2'}, {"numpad3", u'3'}, {"numpad4", u'4'},
        {"numpad5", u'5'}, {"numpad6", u'6'}, {"numpad7", u'7'}, {"numpad8", u'8'}, {"numpad9", u'9'},
        {"decimal", u'.'}, {"add", u'+'}, {"subtract", u'-'}, {"multiply", u'*'}, {"divide", u'/'},
        {"separator", u','}, {"equals", u'='}, {"comma", u','},
    };
    if (auto it = kKeys.find(n); it != kKeys.end()) { ev.key = it->second; return true; }
    if (auto it = kNumpad.find(n); it != kNumpad.end()) { ev.key = Key::Char; ev.ch = it->second; ev.raw = true; return true; }
    return false;
}

// While composing, the Composer takes no Ctrl / Alt key, while mozc.el sends every key and drops its
// preedit when one comes back unconsumed.  Map the Emacs editing keys onto the keys they mean, and swallow
// the rest (Mozc too consumes every key while composing).
bool CtrlToKey(char16_t c, shunti::KeyEvent& ev) {
    using shunti::Key;
    switch (c | 0x20) {
        case 'g': ev.key = Key::Escape; return true;
        case 'h': ev.key = Key::Backspace; return true;
        case 'm': case 'j': ev.key = Key::Enter; return true;
        case 'i': ev.key = Key::Tab; return true;
        case 'f': ev.key = Key::Right; return true;
        case 'b': ev.key = Key::Left; return true;
        case 'n': ev.key = Key::Down; return true;
        case 'p': ev.key = Key::Up; return true;
        case 'a': ev.key = Key::Home; return true;
        case 'e': ev.key = Key::End; return true;
        case 'd': ev.key = Key::Delete; return true;
        default: return false;
    }
}

// ---------------------------------------------------------------- sessions

struct Session {
    shunti::Composer composer;
    bool on = true;           // hiragana (true) or direct
    u16 context;              // set-context: the text left of the cursor (for the next SendKey only, if it starts a composition)
    u16 drop_on_cancel;       // an undo's original text: Mozc drops it on cancel, the Composer commits it
    uint64_t settings = UINT64_MAX;  // the SettingsWatch generation applied to the composer
    Session(Engine& e) : composer(&e.conv, e.learning.get(), e.dict.get()) {
        composer.set_style_log(e.style.get());
        composer.set_context_provider([this]() {
            u16 c;
            c.swap(context);
            return c;
        });
    }
};

struct Reply {
    bool consumed = false;
    bool show_mode = true;
    u16 result;
    std::optional<std::pair<int, int>> deletion;  // offset, length (code points)
};

class Helper {
public:
    Helper(Engine& e, std::optional<size_t> keep, const fs::path& profile)
        : engine_(e), keep_(keep), settings_(profile / L"settings.json") {}

    void Loop() {
        std::string line;
        while (std::getline(std::cin, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::vector<std::string> tokens;
            if (!TokenizeSExpr(line, &tokens) || tokens.size() < 4 || tokens.front() != "(" || tokens.back() != ")")
                ErrorExit(kErrScanError, "S expression in the wrong format");
            uint32_t event_id = 0, session_id = 0;
            if (!ParseU32(tokens[1], event_id)) ErrorExit(kErrWrongTypeArgument, "Event ID is not an integer");
            const std::string& func = tokens[2];
            std::string output;
            if (func == "CreateSession") {
                if (tokens.size() != 4) ErrorExit(kErrWrongNumberOfArguments, "Wrong number of arguments");
                while (sessions_.count(next_id_)) next_id_++;
                session_id = next_id_++;
                sessions_[session_id] = NewSession();
                output = "()";
            } else if (func == "DeleteSession") {
                if (tokens.size() != 5) ErrorExit(kErrWrongNumberOfArguments, "Wrong number of arguments");
                if (!ParseU32(tokens[3], session_id)) ErrorExit(kErrWrongTypeArgument, "Session ID is not an integer");
                if (auto it = sessions_.find(session_id); it != sessions_.end()) {
                    it->second->composer.cancel();
                    spare_ = std::move(it->second);  // keeps the commit history (context, reconversion) for the next session
                    sessions_.erase(it);
                }
                output = "()";
            } else if (func == "SendKey") {
                if (tokens.size() < 6) ErrorExit(kErrWrongNumberOfArguments, "Wrong number of arguments");
                if (!ParseU32(tokens[3], session_id)) ErrorExit(kErrWrongTypeArgument, "Session ID is not an integer");
                Session& s = Get(session_id);
                ApplySettings(s);
                Reply r = SendKey(s, ParseKeys(tokens, 4, tokens.size() - 1));
                output = Output(s, r);
                // set-context is for this key only: a key that started no composition (a cursor move,
                // an idle Space) must not leave it for a later one.
                s.context.clear();
            } else if (func == "SendCommand") {
                if (tokens.size() != 6 && tokens.size() != 7) ErrorExit(kErrWrongNumberOfArguments, "Wrong number of arguments");
                if (!ParseU32(tokens[3], session_id)) ErrorExit(kErrWrongTypeArgument, "Session ID is not an integer");
                const std::string& name = tokens[4];
                std::string text;
                if (name == "convert-reverse" || name == "set-context") {
                    if (tokens.size() != 7) ErrorExit(kErrWrongNumberOfArguments, "Wrong number of arguments");
                    if (tokens[5][0] != '\"' || !UnquoteString(tokens[5], &text)) ErrorExit(kErrWrongTypeArgument, "Wrong text literal");
                } else if (name == "undo") {
                    if (tokens.size() != 6) ErrorExit(kErrWrongNumberOfArguments, "Wrong number of arguments");
                } else {
                    ErrorExit(kErrVoidFunction, "Unknown command");
                }
                Session& s = Get(session_id);
                if (name == "set-context") {
                    // front ends send at most 256 code points; keep the end of a longer one (as mozc-emacs-standalone does)
                    s.context = LastCodePoints(shunti::from_utf8(text), kMaxContextChars);
                    output = "()";
                } else {
                    s.context.clear();  // only the next SendKey takes a context
                    ApplySettings(s);
                    Reply r = name == "undo" ? Undo(s) : ConvertReverse(s, shunti::from_utf8(text));
                    output = Output(s, r);
                }
            } else {
                ErrorExit(kErrVoidFunction, "Unknown function");
            }
            const std::string reply = "((emacs-event-id . " + std::to_string(event_id) + ")(emacs-session-id . " +
                                      std::to_string(session_id) + ")(output . " + output + "))\n";
            std::fwrite(reply.data(), 1, reply.size(), stdout);
            std::fflush(stdout);
        }
    }

private:
    static bool ParseU32(const std::string& s, uint32_t& v) {
        if (s.empty() || s.size() > 10) return false;
        uint64_t x = 0;
        for (char c : s) {
            if (c < '0' || c > '9') return false;
            x = x * 10 + uint64_t(c - '0');
        }
        if (x > 0xFFFFFFFFull) return false;
        v = uint32_t(x);
        return true;
    }

    std::unique_ptr<Session> NewSession() {
        std::unique_ptr<Session> s;
        if (spare_) s = std::move(spare_);
        else s = std::make_unique<Session>(engine_);
        s->on = true;  // mozc.el expects a session that is already on (as mozc-emacs-standalone does)
        s->context.clear();
        s->drop_on_cancel.clear();
        if (keep_) s->composer.set_keep(*keep_);
        ApplySettings(*s);
        return s;
    }

    // Brings the session (and the engine) up to settings.json, unless it is composing: a composition keeps
    // what it started with, as in shunti IME, which reads its settings when typing starts.
    void ApplySettings(Session& s) {
        if (s.composer.composing()) return;
        settings_.Refresh();
        const Settings& v = settings_.get();
        if (s.settings != settings_.generation()) {
            shunti::ComposerOptions& o = s.composer.options;
            o.space_fullwidth = v.space_fullwidth;
            o.punct = v.punct;
            o.digits_fullwidth = v.digits_fullwidth;
            o.numpad = v.numpad;
            o.half_symbols = shunti::from_utf8(v.half_symbols);
            o.live = v.live;
            o.live_display = v.live_display;
            o.live_wait = false;  // needs a timer to convert once typing stops: this helper only answers keys
            o.live_commit = v.live_commit;
            o.punct_commit = v.punct_commit;
            o.caps_alpha = v.caps_alpha;
            s.settings = settings_.generation();
        }
        // Engine-wide: the converter is shared by every session, and so is the page size (the candidate
        // window below reads it too, so the shown page and the digit that picks from it agree).
        shunti::Composer::PAGE = v.page_size;
        if (v.latin_auto != latin_) engine_.conv.set_latin(latin_ = v.latin_auto);
        const float bias = shunti::typo_bias_of(v.typo_level);
        engine_.conv.set_typo(v.typo_fix, bias);  // does nothing when unchanged
    }

    // Starts a session for an id this helper does not know, as Mozc's ClientPool does, instead of exiting.
    Session& Get(uint32_t id) {
        auto it = sessions_.find(id);
        if (it == sessions_.end()) it = sessions_.emplace(id, NewSession()).first;
        return *it->second;
    }

    // A key that goes back to Emacs moves the cursor or edits: the last commit can no longer be undone
    // (Mozc forgets its undo at the next key of any kind), and a retyped word is no longer a retype.
    // ev is the key when the Composer knows it (an idle Backspace erasing the last commit is how it tells
    // a retyped word); anything else counts as a cursor move.
    static void Forget(shunti::Composer& c, const shunti::KeyEvent* ev = nullptr) {
        if (c.composing()) return;
        shunti::KeyEvent move;
        move.key = shunti::Key::Left;
        c.passthrough(ev ? *ev : move);
    }

    Reply SendKey(Session& s, const KeyInput& k) {
        shunti::Composer& c = s.composer;
        Reply r;
        const bool composing = c.composing();
        if (k.kind == KeyInput::Kind::Special) {
            const std::string& n = k.name;
            if (n == "on" || n == "off" || n == "hankaku" || n == "zenkaku" || n == "kanji" || n == "eisu" || n == "kana" || n == "hiragana")
                Forget(c);
            if (n == "on" || ((n == "kana" || n == "hiragana") && !s.on)) {
                s.on = true;
                r.consumed = true;
                return r;
            }
            // eisu (英数) toggles too: Mozc switches to half-width alphanumeric with it, which this helper has as direct
            if (n == "off" || n == "hankaku" || n == "zenkaku" || n == "kanji" || n == "eisu") {
                if (n == "off" || s.on) {
                    if (composing) c.finish();  // Mozc commits what is shown when it is turned off
                    r.result = c.take_commit();
                    s.on = n != "off" && !s.on;
                } else {
                    s.on = true;
                }
                r.consumed = true;
                return r;
            }
        }
        if (!s.on) {  // direct: every other key goes back to Emacs
            Forget(c);
            return r;
        }

        shunti::KeyEvent ev;
        ev.shift = k.shift;
        bool mapped = false;
        if (k.kind == KeyInput::Kind::Char && !k.ctrl && !k.alt) {
            ev.key = shunti::Key::Char;
            ev.ch = k.ch;
            mapped = true;
        } else if (k.kind == KeyInput::Kind::Special && !k.alt) {
            mapped = SpecialToKey(k.name, ev);
            if (mapped && k.ctrl) {
                // Ctrl+Delete hides a candidate (as in MS-IME); other Ctrl+specials mean nothing here.
                if (ev.key == shunti::Key::Delete) ev.ctrl = true;
                else mapped = false;
            }
        } else if (k.kind == KeyInput::Kind::Char && k.ctrl && !k.alt && composing) {
            mapped = CtrlToKey(k.ch, ev);
            ev.shift = false;
        }
        // Shift+Enter commits the first suggestion, which this helper does not show apart from the candidates.
        if (mapped && ev.key == shunti::Key::Enter) ev.shift = false;

        if (!composing) {
            if (!mapped || !c.will_handle(ev)) {  // nothing to compose: the key is Emacs'
                Forget(c, mapped ? &ev : nullptr);
                return r;
            }
        } else if (!mapped) {
            r.consumed = true;  // swallowed while composing, as Mozc does
            return r;
        }
        const bool cancel = ev.key == shunti::Key::Escape;
        c.press(ev);
        r.consumed = true;
        r.result = c.take_commit();
        if (!s.drop_on_cancel.empty()) {
            if (cancel && !c.composing() && r.result == s.drop_on_cancel) r.result.clear();
            if (!c.composing()) s.drop_on_cancel.clear();
        }
        return r;
    }

    // The Composer opens its candidate window (always_cands) only from press(), not when a reconversion
    // starts.  Delete without Ctrl does nothing in a conversion, so it opens the window and changes nothing
    // else: Mozc shows the candidates of a reconversion at once, and elecxzy moves to the original with them.
    static void OpenCandidates(shunti::Composer& c) {
        if (!c.converting()) return;
        shunti::KeyEvent noop;
        noop.key = shunti::Key::Delete;
        c.press(noop);
    }

    Reply Undo(Session& s) {
        shunti::Composer& c = s.composer;
        Reply r;
        r.consumed = true;
        const u16 surface = c.undoable().first;
        if (surface.empty() || c.composing() || !c.undo_commit()) return r;
        s.on = true;
        s.drop_on_cancel = surface;
        r.deletion = std::make_pair(-CodePoints(surface), CodePoints(surface));
        OpenCandidates(c);
        r.result = c.take_commit();
        return r;
    }

    Reply ConvertReverse(Session& s, const u16& text) {
        shunti::Composer& c = s.composer;
        Reply r;
        r.consumed = true;
        if (c.composing()) return r;
        const u16 reading = c.reading_of(text);
        if (reading.empty() || !c.start_reconvert(reading, text)) return r;  // cannot convert: no preedit, as Mozc
        s.on = true;
        s.drop_on_cancel.clear();
        OpenCandidates(c);
        r.result = c.take_commit();
        return r;
    }

    // ------------------------------------------------------------ output

    std::string Output(Session& s, const Reply& r) {
        const shunti::View& v = s.composer.view();
        std::string o = "(";
        const char* mode = s.on ? "hiragana" : "direct";
        if (r.show_mode) o += std::string("(mode . ") + mode + ")";
        o += r.consumed ? "(consumed . t)" : "(consumed . nil)";
        if (!r.result.empty()) o += "(result . ((type . string)(value . " + Q(r.result) + ")))";
        const bool converting = s.composer.converting();
        if (s.on && !v.text.empty()) o += Preedit(v, converting);
        if (s.on && v.cand_open && !v.cands.empty()) o += CandidateWindow(v, converting);
        o += std::string("(status . ((activated . ") + (s.on ? "t" : "nil") + ")(mode . " + mode + ")(comeback-mode . hiragana)))";
        if (s.on && converting && !v.cands.empty()) o += AllCandidates(v);
        if (r.deletion) o += "(deletion-range . ((offset . " + std::to_string(r.deletion->first) + ")(length . " + std::to_string(r.deletion->second) + ")))";
        return o + ")";
    }

    static std::string Segment(const u16& text, const char* annotation, const u16* key) {
        std::string o = std::string("((annotation . ") + annotation + ")(value . " + Q(text) + ")(value-length . " + std::to_string(CodePoints(text)) + ")";
        if (key && !key->empty()) o += "(key . " + Q(*key) + ")";
        return o + ")";
    }

    static std::string Preedit(const shunti::View& v, bool converting) {
        std::string segs;
        int pos = 0;
        int highlighted = -1;
        auto plain = [&](int start, int len) {
            if (len > 0) segs += Segment(v.text.substr(size_t(start), size_t(len)), "underline", nullptr);
        };
        for (size_t i = 0; i < v.spans.size(); i++) {
            const shunti::Span& sp = v.spans[i];
            if (sp.start < pos || sp.len <= 0 || size_t(sp.start + sp.len) > v.text.size()) continue;
            plain(pos, sp.start - pos);
            const bool focused = sp.kind == shunti::SpanKind::Focused;
            if (focused) highlighted = CodePoints(v.text, size_t(sp.start));
            const u16* key = converting && i < v.span_keys.size() ? &v.span_keys[i] : nullptr;
            segs += Segment(v.text.substr(size_t(sp.start), size_t(sp.len)), focused ? "highlight" : "underline", key);
            pos = sp.start + sp.len;
        }
        plain(pos, int(v.text.size()) - pos);
        std::string o = "(preedit . ((cursor . " + std::to_string(CodePoints(v.text, size_t(std::max(0, v.caret)))) + ")(segment " + segs + ")";
        if (highlighted >= 0) o += "(highlighted-position . " + std::to_string(highlighted) + ")";
        return o + "))";
    }

    static std::string CandidateWindow(const shunti::View& v, bool converting) {
        const int page = shunti::Composer::PAGE;
        const int n = int(v.cands.size());
        std::string o = "(candidate-window . (";
        int first = 0, last = std::min(n, page);
        if (converting) {
            const int sel = std::clamp(v.cand_sel, 0, n - 1);
            first = sel / page * page;
            last = std::min(n, first + page);
            o += "(focused-index . " + std::to_string(sel) + ")(size . " + std::to_string(n) + ")";
        } else {
            o += "(size . " + std::to_string(last) + ")";  // the live candidates: one page, nothing to page through
        }
        o += "(candidate";
        for (int i = first; i < last; i++) {
            o += " ((index . " + std::to_string(i) + ")(value . " + Q(v.cands[size_t(i)]) + ")";
            const u16 note = size_t(i) < v.cand_notes.size() ? v.cand_notes[size_t(i)] : u16();
            if (converting || !note.empty()) {
                o += "(annotation . (";
                if (!note.empty()) o += "(description . " + Q(note) + ")";
                if (converting) o += "(shortcut . \"" + std::to_string(i - first + 1) + "\")";
                o += "))";
            }
            o += "(id . " + std::to_string(i) + "))";
        }
        o += ")(position . 0)";
        if (converting) o += "(category . conversion)(display-type . main)(footer . ((index-visible . t)))";
        else o += "(category . suggestion)(display-type . main)(footer . ((label . \"Tabキーで選択\")))";
        o += "(page-size . " + std::to_string(page) + ")))";
        return o;
    }

    static std::string AllCandidates(const shunti::View& v) {
        const int n = int(v.cands.size());
        std::string o = "(all-candidate-words . ((candidates";
        for (int i = 0; i < n; i++) {
            o += " ((id . " + std::to_string(i) + ")(index . " + std::to_string(i) + ")(value . " + Q(v.cands[size_t(i)]) + ")";
            const u16 note = size_t(i) < v.cand_notes.size() ? v.cand_notes[size_t(i)] : u16();
            if (!note.empty()) o += "(annotation . ((description . " + Q(note) + ")))";
            o += ")";
        }
        o += ")(focused-index . " + std::to_string(std::clamp(v.cand_sel, 0, n - 1)) + ")(category . conversion)))";
        return o;
    }

    Engine& engine_;
    std::optional<size_t> keep_;
    std::map<uint32_t, std::unique_ptr<Session>> sessions_;
    std::unique_ptr<Session> spare_;
    uint32_t next_id_ = 1;
    SettingsWatch settings_;
    bool latin_ = true;  // the converter's default
};

BOOL WINAPI OnConsoleCtrl(DWORD) {
    // Learning is written to disk as it happens (shunti::Learning saves on every change), so there is
    // nothing to flush: let the default handler end the process.
    return FALSE;
}

}  // namespace
}  // namespace shunti_emacs

int main() {
    using namespace shunti_emacs;
    // Arguments come from the wide command line: profile paths may hold any character.
    std::vector<std::wstring> args;
    int argc = 0;
    if (wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 0; i < argc; i++) args.emplace_back(argv[i]);
        LocalFree(argv);
    }
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);

    std::wstring profile;
    std::optional<size_t> keep;
    for (size_t i = 1; i < args.size(); i++) {
        const std::wstring& a = args[i];
        auto value = [&](const std::wstring& flag, std::wstring& out) {
            if (a.rfind(flag + L"=", 0) == 0) { out = a.substr(flag.size() + 1); return true; }
            if (a == flag && i + 1 < args.size()) { out = args[++i]; return true; }
            return false;
        };
        std::wstring v;
        if (value(L"--profile_dir", v)) profile = v;
        else if (value(L"--keep", v)) keep = size_t(std::max(1, _wtoi(v.c_str())));
        else if (a == L"--suppress_stderr") {
            FILE* f = nullptr;
            _wfreopen_s(&f, L"NUL", L"a", stderr);
        }
    }
    if (profile.empty()) {
        wchar_t* appdata = nullptr;
        size_t len = 0;
        if (_wdupenv_s(&appdata, &len, L"APPDATA") == 0 && appdata) {
            profile = (fs::path(appdata) / L"shunti-emacs-standalone").wstring();
            free(appdata);
        }
    }
    if (profile.empty() || !IsAbsolutePath(profile))
        ErrorExit(kErrFileError, "The profile directory must be an absolute path: " + WideToUtf8(profile));
    if (profile.size() >= 2 && (profile[0] == L'\\' || profile[0] == L'/') && (profile[1] == L'\\' || profile[1] == L'/'))
        ErrorExit(kErrFileError, "The profile directory must not be a UNC path: " + WideToUtf8(profile));
    std::error_code ec;
    fs::create_directory(profile, ec);
    if (!fs::is_directory(profile, ec)) ErrorExit(kErrFileError, "Cannot create the profile directory: " + WideToUtf8(profile));

    static Engine engine;  // static: outlives everything, as the mapped files do
    OpenEngine(engine, ExeDir(), profile);
    SetConsoleCtrlHandler(OnConsoleCtrl, TRUE);

    std::string keys;
    for (const char* k : kSettingKeys) keys += (keys.empty() ? "" : " ") + std::string(k);
    const std::string greeting = std::string("((mozc-emacs-helper . t)(version . ") + QuoteString(SHUNTI_EMACS_VERSION) +
                                 ")(config . ((preedit-method . roman)))(send-command . (convert-reverse undo set-context))"
                                 "(engine . shunti)(model . " + QuoteString(engine.model) + ")(settings . (" + keys + ")))\n";
    std::fwrite(greeting.data(), 1, greeting.size(), stdout);
    std::fflush(stdout);

    Helper helper(engine, keep, profile);
    helper.Loop();
    return 0;
}
