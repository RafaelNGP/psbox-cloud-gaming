// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include <cstddef>
#include "ui/strings.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <string_view>

namespace xc::ui {

namespace {

constexpr size_t kLangs = static_cast<size_t>(Language::Count);
constexpr size_t kStrs = static_cast<size_t>(Str::Count);

std::atomic<int> g_language{0};
std::atomic<bool> g_reduceMotion{false};

struct LangInfo {
    const char* name;
    const char* code;
    const char* catalog;
    const char* locale;
};

constexpr std::array<LangInfo, kLangs> kInfo = {{
    {"English", "en", "en-us", "en-US"},
    {"Português (Brasil)", "pt-BR", "pt-br", "pt-BR"},
    {"Español", "es", "es-es", "es-ES"},
    {"Français", "fr", "fr-fr", "fr-FR"},
    {"Deutsch", "de", "de-de", "de-DE"},
    {"Italiano", "it", "it-it", "it-IT"},
    {"한국어", "ko", "ko-kr", "ko-KR"},
}};

using Column = std::array<const char*, kStrs>;

#include "ui/i18n/strings_en.inc"
#include "ui/i18n/strings_pt_br.inc"
#include "ui/i18n/strings_es.inc"
#include "ui/i18n/strings_fr.inc"
#include "ui/i18n/strings_de.inc"
#include "ui/i18n/strings_it.inc"
#include "ui/i18n/strings_ko.inc"

constexpr std::array<const Column*, kLangs> kTable = {&kEnglish, &kPortugueseBR, &kSpanish,
                                                      &kFrench,  &kGerman,       &kItalian,
                                                      &kKorean};

static_assert([] {
    for (size_t l = 0; l < kLangs; ++l) {
        if (!kTable[l]) return false;
        for (size_t i = 0; i < kStrs; ++i) {
            const char* s = (*kTable[l])[i];
            if (!s || s[0] == '\0') return false;
        }
    }
    return true;
}(), "Every UI string table column must cover all Str::Count entries with non-empty strings");

const LangInfo& info() { return kInfo[static_cast<size_t>(g_language.load())]; }

}  // namespace

void setLanguage(Language lang) {
    if (static_cast<size_t>(lang) < kLangs) g_language = static_cast<int>(lang);
}

Language language() { return static_cast<Language>(g_language.load()); }

void setReduceMotion(bool on) { g_reduceMotion.store(on, std::memory_order_relaxed); }
bool reduceMotion() { return g_reduceMotion.load(std::memory_order_relaxed); }

const char* languageName(Language lang) {
    auto i = static_cast<size_t>(lang);
    return i < kLangs ? kInfo[i].name : "";
}

const char* languageCode(Language lang) {
    auto i = static_cast<size_t>(lang);
    return i < kLangs ? kInfo[i].code : "en";
}

Language languageFromCode(const std::string& code) {
    for (size_t i = 0; i < kLangs; ++i)
        if (code == kInfo[i].code) return static_cast<Language>(i);
    std::string low;
    low.reserve(code.size());
    for (char c : code) {
        if (c == '_') c = '-';
        low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (low == "pt" || low == "pt-br" || low == "pt-pt") return Language::PortugueseBR;
    if (low == "es" || low == "es-es" || low == "es-mx") return Language::Spanish;
    if (low == "fr" || low == "fr-fr" || low == "fr-ca") return Language::French;
    if (low == "de" || low == "de-de") return Language::German;
    if (low == "it" || low == "it-it") return Language::Italian;
    if (low == "ko" || low == "ko-kr") return Language::Korean;
    return Language::English;
}

const char* catalogLanguage() { return info().catalog; }
const char* gameLocale() { return info().locale; }

const char* tr(Str id) {
    auto i = static_cast<size_t>(id);
    if (i >= kStrs) return "";
    const char* s = (*kTable[static_cast<size_t>(g_language.load())])[i];
    return s && *s ? s : kEnglish[i];
}

std::string clockWarning(bool console, bool partialContent, const std::string& date) {
    if (console) return trf(partialContent ? Str::ClockWrongNotice : Str::ClockWrong, date);
#if defined(__ANDROID__)
    return trf(partialContent ? Str::ClockWrongNoticeDevice : Str::ClockWrongDevice, date);
#else
    return trf(partialContent ? Str::ClockWrongNoticePc : Str::ClockWrongPc, date);
#endif
}

std::string trf(Str id, const std::string& arg) {
    std::string s = tr(id);
    size_t at = s.find("%s");
    if (at != std::string::npos) s.replace(at, 2, arg);
    return s;
}

std::string trf(Str id, const std::string& arg1, const std::string& arg2) {
    std::string s = tr(id);
    size_t at = s.find("%s");
    if (at != std::string::npos) s.replace(at, 2, arg1);
    at = s.find("%s");
    if (at != std::string::npos) s.replace(at, 2, arg2);
    return s;
}

std::string touchpadActionLabel(int actionIndex) {
    switch (actionIndex) {
    case 0: return tr(Str::TouchpadActNone);
    case 1: return tr(Str::TouchpadActGameMenu);
    case 2: return tr(Str::TouchpadActXboxButton);
    case 3: return tr(Str::TouchpadActToggleStats);
    case 4: return tr(Str::TouchpadActToggleMic);
    case 5: return tr(Str::TouchpadActCycleGyro);
    case 6: return tr(Str::TouchpadActCycleTrigger);
    case 7: return "View (Select)";
    case 8: return "Menu (Start)";
    case 9: return "LS (L3)";
    case 10: return "RS (R3)";
    case 11: return "A";
    case 12: return "B";
    case 13: return "X";
    case 14: return "Y";
    case 15: return "LB (L1)";
    case 16: return "RB (R1)";
    case 17: return std::string(tr(Str::DPad)) + " ↑";
    case 18: return std::string(tr(Str::DPad)) + " ↓";
    case 19: return std::string(tr(Str::DPad)) + " ←";
    case 20: return std::string(tr(Str::DPad)) + " →";
    default: return tr(Str::TouchpadActNone);
    }
}

const char* touchpadTriggerLabel(int triggerIndex) {
    switch (triggerIndex) {
    case 0: return tr(Str::TouchpadSwipeUp);
    case 1: return tr(Str::TouchpadSwipeDown);
    case 2: return tr(Str::TouchpadSwipeLeft);
    case 3: return tr(Str::TouchpadSwipeRight);
    case 4: return tr(Str::TouchpadClickLeft);
    case 5: return tr(Str::TouchpadClickRight);
    default: return "";
    }
}

std::string formatXboxServicePlayError(const std::string& rawError) {
    if (rawError.empty()) return {};
    if (rawError.find("ContentOffline") != std::string::npos ||
        rawError.find("Server allocation failed") != std::string::npos ||
        rawError.find("No server matches the request criteria") != std::string::npos) {
        return tr(Str::XboxContentOffline);
    }
    const std::string kClosedPrefix = "the game closed on the server (";
    if (size_t pos = rawError.find(kClosedPrefix); pos != std::string::npos) {
        size_t codeStart = pos + kClosedPrefix.size();
        size_t codeEnd = rawError.find(')', codeStart);
        std::string code = (codeEnd != std::string::npos && codeEnd > codeStart)
                               ? rawError.substr(codeStart, codeEnd - codeStart)
                               : "unknown";
        return trf(Str::XboxGameClosedOnServer, code);
    }
    if (rawError.find("ServerError") != std::string::npos ||
        rawError.find("ServiceError") != std::string::npos ||
        rawError.find("AddAndSignInUserV2Command") != std::string::npos ||
        rawError.find("-2147186503") != std::string::npos) {
        return tr(Str::XboxServerError);
    }
    return {};
}

std::string formatGfnServicePlayError(const std::string& rawError) {
    if (rawError.empty()) return {};
    if (rawError.find("ENTITLEMENT_FAILURE_STATUS") != std::string::npos ||
        rawError.find("8A910006") != std::string::npos) {
        return tr(Str::GfnEntitlementDenied);
    }
    if (rawError.find("STREAMING_NOT_ALLOWED_IN_LIMITED_MODE") != std::string::npos ||
        rawError.find("8A91000D") != std::string::npos) {
        return tr(Str::GfnLimitedModeDenied);
    }
    if (rawError.find("SESSION_LIMIT_EXCEEDED_STATUS") != std::string::npos ||
        rawError.find("4AF1201A") != std::string::npos) {
        return tr(Str::GfnSessionLimitExceeded);
    }
    return {};
}

std::string localizeGenre(std::string_view raw) {
    if (raw.empty()) return {};
    std::string key;
    key.reserve(raw.size());
    for (unsigned char ch : raw) {
        if (ch == ' ' || ch == '-') key.push_back('_');
        else key.push_back(static_cast<char>(std::toupper(ch)));
    }
    while (!key.empty() && key.front() == '_') key.erase(key.begin());
    while (!key.empty() && key.back() == '_') key.pop_back();
    if (key.empty()) return {};

    struct Entry {
        const char* key;
        const char* text[static_cast<size_t>(Language::Count)];
    };
    // Order: English, PortugueseBR, Spanish, French, German, Italian, Korean
    static constexpr Entry kGenres[] = {
        {"FIRST_PERSON_SHOOTER", {"First-Person Shooter", "Tiro em primeira pessoa", "Shooter en primera persona", "Tir à la première personne", "Ego-Shooter", "Sparatutto in prima persona", "1인칭 슈팅"}},
        {"THIRD_PERSON_SHOOTER", {"Third-Person Shooter", "Tiro em terceira pessoa", "Shooter en tercera persona", "Tir à la troisième personne", "Third-Person-Shooter", "Sparatutto in terza persona", "3인칭 슈팅"}},
        {"SHOOTER", {"Shooter", "Tiro", "Shooter", "Tir", "Shooter", "Sparatutto", "슈팅"}},
        {"ACTION_ADVENTURE", {"Action-Adventure", "Ação e aventura", "Acción y aventura", "Action-Aventure", "Action-Adventure", "Azione e avventura", "액션 어드벤처"}},
        {"ACTION", {"Action", "Ação", "Acción", "Action", "Action", "Azione", "액션"}},
        {"ADVENTURE", {"Adventure", "Aventura", "Aventura", "Aventure", "Abenteuer", "Avventura", "어드벤처"}},
        {"ROLE_PLAYING", {"RPG", "RPG", "RPG", "RPG", "Rollenspiel", "GDR", "RPG"}},
        {"ROLE_PLAYING_GAME", {"RPG", "RPG", "RPG", "RPG", "Rollenspiel", "GDR", "RPG"}},
        {"ACTION_RPG", {"Action RPG", "RPG de ação", "RPG de acción", "Action-RPG", "Action-RPG", "GDR d'azione", "액션 RPG"}},
        {"RPG", {"RPG", "RPG", "RPG", "RPG", "Rollenspiel", "GDR", "RPG"}},
        {"SURVIVAL", {"Survival", "Sobrevivência", "Supervivencia", "Survie", "Überleben", "Sopravvivenza", "생존"}},
        {"HORROR", {"Horror", "Terror", "Terror", "Horreur", "Horror", "Horror", "공포"}},
        {"SURVIVAL_HORROR", {"Survival Horror", "Terror de sobrevivência", "Survival Horror", "Survival Horror", "Survival-Horror", "Survival Horror", "서바이벌 호러"}},
        {"INDIE", {"Indie", "Indie", "Indie", "Indépendant", "Indie", "Indie", "인디"}},
        {"SIMULATION", {"Simulation", "Simulação", "Simulación", "Simulation", "Simulation", "Simulazione", "시뮬레이션"}},
        {"SIMULATOR", {"Simulation", "Simulação", "Simulación", "Simulation", "Simulation", "Simulazione", "시뮬레이션"}},
        {"STRATEGY", {"Strategy", "Estratégia", "Estrategia", "Stratégie", "Strategie", "Strategia", "전략"}},
        {"REAL_TIME_STRATEGY", {"Real-Time Strategy", "Estratégia em tempo real", "Estrategia en tiempo real", "Stratégie en temps réel", "Echtzeitstrategie", "Strategia in tempo reale", "실시간 전략"}},
        {"TURN_BASED_STRATEGY", {"Turn-Based Strategy", "Estratégia por turnos", "Estrategia por turnos", "Stratégie au tour par tour", "Rundenstrategie", "Strategia a turni", "턴제 전략"}},
        {"RACING", {"Racing", "Corrida", "Carreras", "Course", "Rennen", "Corse", "레이싱"}},
        {"SPORTS", {"Sports", "Esportes", "Deportes", "Sport", "Sport", "Sport", "스포츠"}},
        {"PUZZLE", {"Puzzle", "Quebra-cabeça", "Puzle", "Réflexion", "Puzzle", "Rompicapo", "퍼즐"}},
        {"PLATFORMER", {"Platformer", "Plataforma", "Plataformas", "Plateforme", "Plattformer", "Platform", "플랫포머"}},
        {"PLATFORM", {"Platformer", "Plataforma", "Plataformas", "Plateforme", "Plattformer", "Platform", "플랫포머"}},
        {"FIGHTING", {"Fighting", "Luta", "Lucha", "Combat", "Kampfspiel", "Picchiaduro", "격투"}},
        {"CASUAL", {"Casual", "Casual", "Casual", "Occasionnel", "Casual", "Casual", "캐주얼"}},
        {"MMO", {"MMO", "MMO", "MMO", "MMO", "MMO", "MMO", "MMO"}},
        {"MMORPG", {"MMORPG", "MMORPG", "MMORPG", "MMORPG", "MMORPG", "MMORPG", "MMORPG"}},
        {"MOBA", {"MOBA", "MOBA", "MOBA", "MOBA", "MOBA", "MOBA", "MOBA"}},
        {"OPEN_WORLD", {"Open World", "Mundo aberto", "Mundo abierto", "Monde ouvert", "Offene Welt", "Mondo aperto", "오픈 월드"}},
        {"SANDBOX", {"Sandbox", "Sandbox", "Sandbox", "Bac à sable", "Sandbox", "Sandbox", "샌드박스"}},
        {"STEALTH", {"Stealth", "Furtividade", "Sigilo", "Infiltration", "Stealth", "Stealth", "잠입"}},
        {"ARCADE", {"Arcade", "Arcade", "Arcade", "Arcade", "Arcade", "Arcade", "아케이드"}},
        {"FAMILY", {"Family", "Família", "Familia", "Famille", "Familie", "Famiglia", "가족"}},
        {"MUSIC", {"Music", "Música", "Música", "Musique", "Musik", "Musica", "음악"}},
        {"RHYTHM", {"Rhythm", "Ritmo", "Ritmo", "Rythme", "Rhythmus", "Ritmo", "리듬"}},
        {"FREE_TO_PLAY", {"Free to Play", "Grátis para jogar", "Gratis para jugar", "Gratuit", "Kostenlos spielbar", "Gratis", "무료 플레이"}},
        {"MULTIPLAYER", {"Multiplayer", "Multijogador", "Multijugador", "Multijoueur", "Mehrspieler", "Multigiocatore", "멀티플레이어"}},
        {"CO_OP", {"Co-op", "Cooperativo", "Cooperativo", "Coopératif", "Koop", "Cooperativo", "협동"}},
        {"COOP", {"Co-op", "Cooperativo", "Cooperativo", "Coopératif", "Koop", "Cooperativo", "협동"}},
        {"BATTLE_ROYALE", {"Battle Royale", "Battle Royale", "Battle Royale", "Battle Royale", "Battle Royale", "Battle Royale", "배틀 로얄"}},
        {"CARD_GAME", {"Card Game", "Jogo de cartas", "Juego de cartas", "Jeu de cartes", "Kartenspiel", "Gioco di carte", "카드 게임"}},
        {"BOARD_GAME", {"Board Game", "Jogo de tabuleiro", "Juego de mesa", "Jeu de société", "Brettspiel", "Gioco da tavolo", "보드 게임"}},
        {"ROGUELIKE", {"Roguelike", "Roguelike", "Roguelike", "Roguelike", "Roguelike", "Roguelike", "로그라이크"}},
        {"ROGUELITE", {"Roguelite", "Roguelite", "Roguelite", "Roguelite", "Roguelite", "Roguelite", "로그라이트"}},
        {"HACK_AND_SLASH", {"Hack and Slash", "Hack and Slash", "Hack and Slash", "Hack and Slash", "Hack and Slash", "Hack and Slash", "핵 앤 슬래시"}},
        {"MASSIVELY_MULTIPLAYER_ONLINE", {"MMO", "MMO", "MMO", "MMO", "MMO", "MMO", "MMO"}},
        {"MULTIPLAYER_ONLINE_BATTLE_ARENA", {"MOBA", "MOBA", "MOBA", "MOBA", "MOBA", "MOBA", "MOBA"}},
        {"DEMO", {"Demos", "Demos", "Demos", "Démos", "Demos", "Demo", "데모"}},
        {"TECH_DEMO", {"Tech Demos", "Demos técnicas", "Demos técnicas", "Démos techniques", "Tech-Demos", "Demo tecniche", "테크 데모"}},
        {"SINGLE_PLAYER", {"Single-Player", "Um jogador", "Un jugador", "Solo", "Einzelspieler", "Giocatore singolo", "싱글 플레이어"}},
        {"TACTICAL", {"Tactical", "Tático", "Táctico", "Tactique", "Taktik", "Tattico", "전술"}},
        {"DRIVING", {"Driving", "Direção", "Conducción", "Conduite", "Fahren", "Guida", "드라이빙"}},
        {"PARTY", {"Party", "Festa", "Fiesta", "Fête", "Party", "Party", "파티"}},
        {"KIDS", {"Kids", "Infantil", "Infantil", "Enfants", "Kinder", "Bambini", "어린이"}},
        {"EDUCATION", {"Education", "Educativo", "Educación", "Éducation", "Bildung", "Educativo", "교육"}},
        {"VISUAL_NOVEL", {"Visual Novel", "Visual Novel", "Novela visual", "Visual Novel", "Visual Novel", "Visual Novel", "비주얼 노벨"}},
        {"VR", {"VR", "RV", "RV", "VR", "VR", "VR", "VR"}},
    };

    const size_t langIdx = std::min(static_cast<size_t>(language()), kLangs - 1);
    for (const auto& e : kGenres) {
        if (key == e.key) return e.text[langIdx];
    }

    // Clean Title-Case fallback so raw UPPER_SNAKE_CASE enums never leak into the UI.
    std::string out;
    out.reserve(key.size());
    bool capNext = true;
    for (unsigned char ch : key) {
        if (ch == '_') {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
            capNext = true;
        } else {
            out.push_back(static_cast<char>(capNext ? std::toupper(ch) : std::tolower(ch)));
            capNext = false;
        }
    }
    return out;
}

}  // namespace xc::ui
