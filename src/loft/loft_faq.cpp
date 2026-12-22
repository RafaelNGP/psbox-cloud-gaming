// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
#include "loft/loft_faq.h"

#include "platform/platform.h"

#include <algorithm>
#include <cctype>
#include <thread>

namespace xc::loft {
namespace {

std::string normalizeLangTag(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        if (c == '_') out.push_back('-');
        else if (c != ' ' && c != '\t') out.push_back(c);
    }
    const auto dash = out.find('-');
    if (dash == std::string::npos) {
        std::transform(out.begin(), out.end(), out.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return out;
    }
    std::string lang = out.substr(0, dash);
    std::string region = out.substr(dash + 1);
    std::transform(lang.begin(), lang.end(), lang.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::transform(region.begin(), region.end(), region.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return lang + "-" + region;
}

const FaqTranslation* findTranslation(const FaqEntry& entry, const std::string& targetTag) {
    const std::string norm = normalizeLangTag(targetTag);
    if (auto it = entry.translations.find(norm); it != entry.translations.end()) {
        return &it->second;
    }
    // Try base language match (e.g. "pt" for "pt-BR").
    const auto dash = norm.find('-');
    const std::string base = (dash == std::string::npos) ? norm : norm.substr(0, dash);
    for (const auto& [k, v] : entry.translations) {
        const std::string kn = normalizeLangTag(k);
        const auto kdash = kn.find('-');
        const std::string kbase = (kdash == std::string::npos) ? kn : kn.substr(0, kdash);
        if (kbase == base) return &v;
    }
    return nullptr;
}

} // namespace

LoftFaqStore::LoftFaqStore() : entries_(embeddedFallbackEntries()) {}

std::string LoftFaqStore::cachePath() const {
    if (!cachePathOverride_.empty()) return cachePathOverride_;
    const std::string dir = platform::dataDir();
    return dir.empty() ? std::string() : (dir + "/loft-faq-cache.json");
}

std::vector<FaqEntry> LoftFaqStore::embeddedFallbackEntries() {
    auto mk = [](const char* slug, const char* cat, int order,
                 std::initializer_list<std::pair<const char*, FaqTranslation>> trans) {
        FaqEntry e;
        e.slug = slug;
        e.category = cat;
        e.sortOrder = order;
        for (const auto& [lang, pair] : trans) {
            e.translations[lang] = pair;
        }
        return e;
    };

    return {
        mk("earn_gold", "gold", 10, {
            {"pt-BR", {"Como conseguir PSBox Gold?",
                       "Você pode ganhar PSBox Gold todos os dias na Roleta Diária dentro do Loft e também "
                       "vencendo partidas de UM, Kart, TCG e Poker (com apostas).\n\n"
                       "Fique atento a eventos e presentes entregues na porta do Loft — alguns trazem "
                       "PSBox Gold, boosters ou itens especiais. Você também pode apoiar o projeto no "
                       "menu do Loft (Apoiar o Projeto) para receber PSBox Gold."}},
            {"en", {"How do I earn PSBox Gold?",
                    "You can earn PSBox Gold every day from the Daily Wheel inside the Loft and by "
                    "winning UM, Kart, TCG, and Poker (stakes) matches.\n\n"
                    "Watch out for events and gifts delivered at the Loft door — some grant PSBox Gold, "
                    "boosters, or special items. You can also support the project from the Loft menu "
                    "(Support the Project) to receive PSBox Gold."}},
            {"es", {"¿Cómo conseguir PSBox Gold?",
                    "Puedes ganar PSBox Gold cada día en la Ruleta Diaria del Loft y ganando partidas "
                    "de UM, Kart, TCG y Poker (con apuestas).\n\n"
                    "Atento a los eventos y regalos en la puerta del Loft. También puedes apoyar el "
                    "proyecto desde el menú del Loft para recibir PSBox Gold."}},
            {"fr", {"Comment gagner des PSBox Gold ?",
                    "Vous pouvez gagner des PSBox Gold chaque jour à la Roue Quotidienne du Loft et en "
                    "remportant des parties d'UM, Kart, TCG et Poker (avec mises).\n\n"
                    "Surveillez les événements et cadeaux à la porte du Loft."}},
            {"de", {"Wie bekomme ich PSBox Gold?",
                    "Du kannst täglich PSBox Gold am Glücksrad im Loft sowie durch Siege in UM, Kart, "
                    "TCG und Poker (mit Einsatz) verdienen.\n\n"
                    "Achte auf Events und Geschenke an der Loft-Tür."}},
            {"it", {"Come ottengo PSBox Gold?",
                    "Puoi guadagnare PSBox Gold ogni giorno alla Ruota Giornaliera nel Loft e vincendo "
                    "partite di UM, Kart, TCG e Poker (con puntate).\n\n"
                    "Controlla gli eventi e i regali alla porta del Loft."}},
        }),
        mk("use_gold", "gold", 20, {
            {"pt-BR", {"Para que serve o PSBox Gold?",
                       "O PSBox Gold é a moeda principal do Loft:\n"
                       "• Comprar móveis, decorações, comidas e bebidas na Loja do Loft.\n"
                       "• Personalizar seu avatar com roupas, fantasias sazonais, cabelos, chapéus e acessórios.\n"
                       "• Comprar pacotes de Booster (8 cartas) e cartas semanais do PSBox TCG.\n"
                       "• Converter em fichas de Poker (1 PSBox Gold = 1.000 fichas) e resgatar de volta quando quiser."}},
            {"en", {"What is PSBox Gold used for?",
                    "PSBox Gold is the main currency in the Loft:\n"
                    "• Buy furniture, decor, food, and drinks in the Loft Shop.\n"
                    "• Customize your avatar with outfits, seasonal costumes, hair, hats, and accessories.\n"
                    "• Buy TCG Booster packs (8 cards) and weekly showcase cards.\n"
                    "• Convert into Poker chips (1 PSBox Gold = 1,000 chips) and cash back anytime."}},
            {"es", {"¿Para qué sirve el PSBox Gold?",
                    "• Comprar muebles, decoración, comidas y bebidas en la tienda.\n"
                    "• Personalizar tu avatar con ropa, disfraces, peinados y accesorios.\n"
                    "• Comprar sobres de TCG (8 cartas) y cartas semanales.\n"
                    "• Convertir en fichas de Poker (1 PSBox Gold = 1.000 fichas)."}},
            {"fr", {"À quoi servent les PSBox Gold ?",
                    "• Acheter des meubles, décorations, plats et boissons.\n"
                    "• Personnaliser votre avatar (tenues, costumes, accessoires).\n"
                    "• Acheter des boosters TCG (8 cartes).\n"
                    "• Convertir en jetons de Poker (1 PSBox Gold = 1 000 jetons)."}},
            {"de", {"Wofür wird PSBox Gold verwendet?",
                    "• Möbel, Deko, Essen und Getränke im Shop kaufen.\n"
                    "• Avatar mit Outfits, Kostümen und Accessoires anpassen.\n"
                    "• TCG-Boosterpacks (8 Karten) kaufen.\n"
                    "• In Poker-Chips tauschen (1 PSBox Gold = 1.000 Chips)."}},
            {"it", {"A cosa serve PSBox Gold?",
                    "• Acquistare mobili, decorazioni, cibo e bevande nel negozio.\n"
                    "• Personalizzare l'avatar con abiti, costumi e accessori.\n"
                    "• Acquistare booster TCG (8 carte).\n"
                    "• Convertire in fiches da Poker (1 PSBox Gold = 1.000 fiches)."}},
        }),
        mk("coop_friends", "multiplayer", 30, {
            {"pt-BR", {"Como jogar co-op e visitar amigos no Loft?",
                       "Abra o Menu do Loft e selecione Multiplayer:\n"
                       "• Criar Sala: gera um código de 4 dígitos para compartilhar com seus amigos.\n"
                       "• Entrar com Código: digite o código da sala de um amigo para visitar o Loft dele.\n\n"
                       "Dentro da sala vocês podem sentar juntos nas mesas de UM e Poker (várias mesas "
                       "independentes!), assistir partidas como espectador, desafiar no TCG e disputar "
                       "corridas de Kart. Visitantes também podem posicionar comidas e bebidas para compartilhar!"}},
            {"en", {"How do I play co-op and visit friends in the Loft?",
                    "Open the Loft Menu and select Multiplayer:\n"
                    "• Create Room: generates a 4-digit code to share with friends.\n"
                    "• Join with Code: enter a friend's room code to visit their Loft.\n\n"
                    "Inside the room you can sit together at UM and Poker tables (multiple independent "
                    "tables!), spectate matches, duel in TCG, and race in Kart. Guests can also place "
                    "food and drinks in the host's room to share!"}},
            {"es", {"¿Cómo jugar en cooperativo y visitar amigos en el Loft?",
                    "Abre el menú del Loft y selecciona Multijugador:\n"
                    "• Crear sala: genera un código de 4 dígitos.\n"
                    "• Unirse con código: entra al Loft de un amigo."}},
            {"fr", {"Comment jouer en coop et visiter des amis dans le Loft ?",
                    "Ouvrez le menu du Loft → Multijoueur :\n"
                    "• Créer un salon : génère un code à 4 chiffres.\n"
                    "• Rejoindre avec un code : visitez le Loft d'un ami."}},
            {"de", {"Wie spiele ich Koop und besuche Freunde im Loft?",
                    "Öffne das Loft-Menü → Multiplayer:\n"
                    "• Raum erstellen: erzeugt einen 4-stelligen Code.\n"
                    "• Mit Code beitreten: besuche das Loft eines Freundes."}},
            {"it", {"Come gioco in co-op e visito gli amici nel Loft?",
                    "Apri il menu del Loft → Multigiocatore:\n"
                    "• Crea stanza: genera un codice di 4 cifre.\n"
                    "• Entra con codice: visita il Loft di un amico."}},
        }),
        mk("poker_chips", "minigames", 40, {
            {"pt-BR", {"Como funcionam as fichas do Poker?",
                       "Cada mesa de Poker pode ser iniciada no modo Casual (fichas gratuitas, sem apostas) "
                       "ou Com Apostas (online, fichas persistentes vinculadas à conta).\n\n"
                       "A conversão é sempre 1 PSBox Gold = 1.000 fichas (e 1.000 fichas = 1 PSBox Gold). "
                       "Fichas fracionárias ficam guardadas na sua carteira de Poker. Ao sair voluntariamente "
                       "de uma mesa com apostas, suas fichas disponíveis voltam para a carteira enquanto o que "
                       "já foi apostado continua em disputa na mão atual."}},
            {"en", {"How do Poker chips work?",
                    "Each Poker table can start in Casual mode (free chips, no stakes) or Stakes mode "
                    "(online, persistent chips tied to your account).\n\n"
                    "The exchange rate is always 1 PSBox Gold = 1,000 chips (and 1,000 chips = 1 PSBox Gold). "
                    "Leftover chips stay in your Poker wallet."}},
            {"es", {"¿Cómo funcionan las fichas de Poker?",
                    "Cada mesa puede ser Casual (gratis) o Con Apuestas (online). Conversión: 1 PSBox Gold = 1.000 fichas."}},
            {"fr", {"Comment fonctionnent les jetons de Poker ?",
                    "Chaque table peut être en mode Détente ou Avec mises. Taux : 1 PSBox Gold = 1 000 jetons."}},
            {"de", {"Wie funktionieren Poker-Chips?",
                    "Casual (kostenlos) oder Mit Einsatz (online). Kurs: 1 PSBox Gold = 1.000 Chips."}},
            {"it", {"Come funzionano le fiches del Poker?",
                    "Casual (gratis) o Con puntate (online). Cambio: 1 PSBox Gold = 1.000 fiches."}},
        }),
        mk("tcg_boosters", "minigames", 50, {
            {"pt-BR", {"Como funciona o PSBox TCG e os Boosters?",
                       "Cada pacote de Booster contém 8 cartas, com a carta mais rara revelada sempre por "
                       "último. Abra seus pacotes diretamente do inventário com animação de flip e "
                       "arraste cada carta para o lado para revelar a próxima.\n\n"
                       "Monte seu grimório de 30 cartas, duele contra a IA ou enfrente amigos na Arena Online "
                       "(fila casual ou código PIN de 4 dígitos)."}},
            {"en", {"How do PSBox TCG and Boosters work?",
                    "Each Booster pack contains 8 cards, with the rarest card revealed last. "
                    "Open packs from your inventory, flip cards, and swipe to reveal the next.\n\n"
                    "Build a 30-card deck and battle AI or friends in the Online Arena."}},
            {"es", {"¿Cómo funcionan PSBox TCG y los sobres?",
                    "Cada sobre tiene 8 cartas; la más rara sale al final. Ábrelos desde el inventario."}},
            {"fr", {"Comment fonctionnent PSBox TCG et les boosters ?",
                    "Chaque booster contient 8 cartes, la plus rare en dernier."}},
            {"de", {"Wie funktionieren PSBox TCG und Booster?",
                    "Jedes Booster enthält 8 Karten; die seltenste kommt zuletzt."}},
            {"it", {"Come funzionano PSBox TCG e i booster?",
                    "Ogni bustina contiene 8 carte, la più rara viene svelata per ultima."}},
        }),
        mk("gifts_events", "loft", 60, {
            {"pt-BR", {"Como funcionam Presentes e Itens Sazonais?",
                       "Quando você recebe um presente, uma caixa aparece perto da porta do seu Loft. "
                       "Interaja com ela para resgatar Gold, móveis, fantasias, cartas ou pacotes de Booster.\n\n"
                       "A loja é dinâmica: itens sazonais entram e saem automaticamente em datas especiais "
                       "e novos itens são baixados sob demanda sem precisar reinstalar o app."}},
            {"en", {"How do Gifts and Seasonal Items work?",
                    "When you receive a gift, a box appears near your Loft door. Interact to claim Gold, "
                    "furniture, costumes, cards, or Booster packs.\n\n"
                    "The shop is dynamic: seasonal items appear on special dates and new items download "
                    "on demand without reinstalling the app."}},
            {"es", {"¿Cómo funcionan los regalos y artículos de temporada?",
                    "Los regalos aparecen junto a la puerta del Loft y los artículos nuevos se descargan automáticamente."}},
            {"fr", {"Comment fonctionnent les cadeaux et objets saisonniers ?",
                    "Les cadeaux apparaissent près de la porte du Loft et les nouveautés se téléchargent automatiquement."}},
            {"de", {"Wie funktionieren Geschenke und saisonale Items?",
                    "Geschenke erscheinen an der Tür; neue Items werden automatisch heruntergeladen."}},
            {"it", {"Come funzionano regali e oggetti stagionali?",
                    "I regali compaiono alla porta e i nuovi oggetti si scaricano automaticamente."}},
        }),
        mk("controls_ds", "loft", 70, {
            {"pt-BR", {"Controles, Mouse e Modo Duas Telas (Android DS)",
                       "O PSBox Loft funciona com controle físico, teclado/mouse e touchscreen:\n"
                       "• No PC/Linux, você pode usar o cursor do mouse para posicionar móveis no modo Design.\n"
                       "• Em consoles Android DS, os minigames usam a tela superior para o campo/mesa e a "
                       "tela inferior para sua mão, controles e saldo de PSBox Gold.\n"
                       "• Este FAQ é exibido completo em uma única tela para facilitar a leitura em qualquer aparelho."}},
            {"en", {"Controls, Mouse, and Dual-Screen Mode (Android DS)",
                    "PSBox Loft supports gamepads, keyboard/mouse, and touchscreens:\n"
                    "• On PC/Linux, use the mouse cursor to place furniture in Design mode.\n"
                    "• On dual-screen Android devices (DS), minigames show the table on top and your hand "
                    "and controls on the bottom.\n"
                    "• This FAQ stays unified on a single screen for easy reading on every device."}},
            {"es", {"Controles, ratón y modo doble pantalla (Android DS)",
                    "Compatible con mando, teclado/ratón y táctil. Este FAQ se muestra completo en una sola pantalla."}},
            {"fr", {"Contrôles, souris et mode double écran (Android DS)",
                    "Compatible manette, clavier/souris et tactile. Cette FAQ reste sur un seul écran."}},
            {"de", {"Steuerung, Maus und Dual-Screen-Modus (Android DS)",
                    "Unterstützt Gamepad, Maus/Tastatur und Touch. Dieses FAQ bleibt auf einem Bildschirm."}},
            {"it", {"Comandi, mouse e modalità doppio schermo (Android DS)",
                    "Supporta gamepad, mouse/tastiera e touch. Questa FAQ resta su un unico schermo."}},
        }),
    };
}

bool LoftFaqStore::parsePayloadInto(const json::Value& payload, std::vector<FaqEntry>& outEntries, int64_t& outVersion) const {
    if (!payload.isObject()) return false;
    const auto& arr = payload["entries"];
    if (!arr.isArray()) return false;

    std::vector<FaqEntry> parsed;
    for (size_t i = 0; i < arr.size(); ++i) {
        const auto& item = arr[i];
        if (!item.isObject()) continue;
        FaqEntry e;
        e.slug = item["slug"].str();
        e.category = item["category"].str();
        if (e.category.empty()) e.category = "general";
        e.sortOrder = static_cast<int>(item["sortOrder"].asInt(static_cast<int64_t>(i * 10)));
        e.updated = item["updated"].asInt(0);
        const auto& trans = item["translations"];
        if (trans.isObject()) {
            for (const auto& [rawLang, pair] : trans.members()) {
                if (!pair.isObject()) continue;
                FaqTranslation t;
                t.question = pair["question"].str();
                t.answer = pair["answer"].str();
                if (!t.question.empty() && !t.answer.empty()) {
                    e.translations[normalizeLangTag(rawLang)] = std::move(t);
                }
            }
        }
        if (!e.slug.empty() && !e.translations.empty()) {
            parsed.push_back(std::move(e));
        }
    }
    if (parsed.empty()) return false;
    std::stable_sort(parsed.begin(), parsed.end(), [](const FaqEntry& a, const FaqEntry& b) {
        return a.sortOrder < b.sortOrder;
    });
    outEntries = std::move(parsed);
    outVersion = payload["version"].asInt(1);
    return true;
}

bool LoftFaqStore::loadCache() {
    cacheLoaded_ = true;
    const std::string path = cachePath();
    if (path.empty()) return false;
    std::string raw;
    if (!platform::readFile(path, raw) || raw.empty()) return false;
    auto parsed = json::parse(raw);
    if (!parsed || !parsed->isObject()) return false;
    std::vector<FaqEntry> loaded;
    int64_t ver = 0;
    if (!parsePayloadInto(*parsed, loaded, ver)) return false;
    entries_ = std::move(loaded);
    version_ = ver;
    etag_ = (*parsed)["_etag"].str();
    hasServerData_ = true;
    lastStatus_ = "cache";
    return true;
}

void LoftFaqStore::saveCache(const json::Value& payload) const {
    const std::string path = cachePath();
    if (path.empty()) return;
    json::Value stored = payload;
    if (!etag_.empty()) stored.set("_etag", etag_);
    platform::writeFileAtomic(path, stored.dump());
}

bool LoftFaqStore::applyServerPayload(const json::Value& payload, const std::string& etag) {
    std::vector<FaqEntry> loaded;
    int64_t ver = 0;
    if (!parsePayloadInto(payload, loaded, ver)) return false;
    entries_ = std::move(loaded);
    version_ = ver;
    if (!etag.empty()) etag_ = etag;
    else etag_ = "\"faq-" + std::to_string(ver) + "\"";
    hasServerData_ = true;
    lastStatus_ = "synced";
    saveCache(payload);
    return true;
}

void LoftFaqStore::syncIfNeeded(int64_t serverVersion, const Fetch& fetch, bool force) {
    if (!fetch || pending_) return;
    if (!cacheLoaded_) loadCache();
    if (!force && serverVersion <= 0) return;
    if (!force && version_ == serverVersion) return;

    auto task = std::make_shared<PendingFetch>();
    task->force = force;
    pending_ = task;
    lastStatus_ = "syncing";
    const std::string currentEtag = force ? std::string() : etag_;
    std::thread([task, fetch, currentEtag]() {
        auto req = json::Value::object();
        req.set("faq", currentEtag);
        task->response = fetch(std::move(req));
        task->done.store(true, std::memory_order_release);
    }).detach();
}

bool LoftFaqStore::poll() {
    if (!pending_ || !pending_->done.load(std::memory_order_acquire)) return false;
    auto task = std::move(pending_);
    if (!task->response.isObject()) {
        lastStatus_ = "offline";
        return false;
    }
    if (task->response["notModified"].asBool()) {
        lastStatus_ = "synced";
        return false;
    }
    const std::string etag = task->response["etag"].str();
    if (applyServerPayload(task->response, etag)) {
        return true;
    }
    lastStatus_ = "offline";
    return false;
}

std::vector<ResolvedFaqEntry> LoftFaqStore::resolvedEntries(ui::Language lang) const {
    const std::string want = ui::languageCode(lang);
    std::vector<ResolvedFaqEntry> out;
    out.reserve(entries_.size());
    for (const auto& e : entries_) {
        const FaqTranslation* tr = findTranslation(e, want);
        if (!tr) tr = findTranslation(e, "en");
        if (!tr) tr = findTranslation(e, "pt-BR");
        if (!tr && !e.translations.empty()) tr = &e.translations.begin()->second;
        if (!tr) continue;
        out.push_back({e.slug, e.category, tr->question, tr->answer});
    }
    return out;
}

} // namespace xc::loft
