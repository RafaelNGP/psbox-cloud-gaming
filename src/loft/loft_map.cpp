// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP

#include "loft/loft_map.h"
#include "loft/minigames/arcade/arcade_game.h"
#include "loft/loft_text.h"

#include <algorithm>
#include <set>
#include <cmath>
#include <ctime>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "util/fs.h"
#include "util/json.h"

namespace xc::loft {

namespace {

int normalizeRot(int rot) {
    int r = rot % 4;
    return r < 0 ? r + 4 : r;
}

std::string todayDateString() {
    std::time_t now = std::time(nullptr);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char buf[16];
    if (std::strftime(buf, sizeof(buf), "%Y-%m-%d", &utc) == 0) {
        return "1970-01-01";
    }
    return buf;
}

bool rectsOverlap(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh) {
    return ax < bx + bw && ax + aw > bx && ay < by + bh && ay + ah > by;
}

bool rectContains(int outerX, int outerY, int outerW, int outerH,
                  int innerX, int innerY, int innerW, int innerH) {
    return innerX >= outerX && innerY >= outerY &&
           innerX + innerW <= outerX + outerW &&
           innerY + innerH <= outerY + outerH;
}

std::string makeOptionKey(const std::string& kindOrCategory, const std::string& id) {
    return kindOrCategory + ":" + id;
}

int itemPriorityTier(const PlacedItem& item, const FurnitureSpec* spec) {
    if (item.onSurface) return 3;
    if (!spec) return 2;
    switch (spec->placement) {
        case PlacementType::Floor:
        case PlacementType::Tall:
            return 2;
        case PlacementType::Window:
            return 1;
        case PlacementType::Rug:
            return 0;
    }
    return 2;
}

const char* currencyToString(Currency /*c*/) {
    return "gold";
}

Currency parseCurrency(const json::Value& /*v*/, Currency /*fallback*/ = Currency::Gold) {
    // Legacy "points" / 0 and "gold" / 1 unify 1:1 into Currency::Gold.
    return Currency::Gold;
}

ui::Color readColor(const json::Value& v, ui::Color fallback) {
    if (!v.isNumber()) return fallback;
    int64_t raw = v.asInt(static_cast<int64_t>(fallback));
    if (raw < 0) return fallback;
    return static_cast<ui::Color>(static_cast<uint32_t>(raw));
}

bool parseNonNegInt(std::string_view sv, int& out) {
    if (sv.empty()) return false;
    int val = 0;
    for (char c : sv) {
        if (c < '0' || c > '9') return false;
        if (val > (std::numeric_limits<int>::max() - (c - '0')) / 10) return false;
        val = val * 10 + (c - '0');
    }
    out = val;
    return true;
}

} // namespace

const std::vector<FurnitureSpec>& furnitureCatalog() {
    static const std::vector<FurnitureSpec> kCatalog = {
        FurnitureSpec{
            "tv_wall", "TV 4K OLED",
            "TV OLED ultrafina sem bordas na parede do loft. Interaja para ligar ou desligar.",
            5, 2, PlacementType::Window, false, true, false, false, false, false, 0,
            Currency::Gold, 1000,
            LightEmitterSpec{false, 0, ui::rgba(56, 189, 248, 140)},
            ConsumableSpec{},
            0, {}, {}, 0, 0, {}, ObjectBehavior{TvModel::Oled, {}}
        },
        FurnitureSpec{
            "tv_cinema", "TV 4K Cinema",
            "TV 4K widescreen com soundbar integrada. Interaja para ligar ou desligar.",
            5, 2, PlacementType::Window, false, true, false, false, false, false, 0,
            Currency::Gold, 1750,
            LightEmitterSpec{false, 0, ui::rgba(56, 189, 248, 140)},
            ConsumableSpec{},
            0, {}, {}, 0, 0, {}, ObjectBehavior{TvModel::Cinema, {}}
        },
        FurnitureSpec{
            "tv_frame", "TV Galeria Frame",
            "TV 4K com moldura chanfrada estilo galeria. Interaja para ligar ou desligar.",
            5, 2, PlacementType::Window, false, true, false, false, false, false, 0,
            Currency::Gold, 950,
            LightEmitterSpec{false, 0, ui::rgba(56, 189, 248, 140)},
            ConsumableSpec{},
            0, {}, {}, 0, 0, {}, ObjectBehavior{TvModel::Gallery, {}}
        },
        FurnitureSpec{
            "tv_rack", "Rack da TV",
            "Rack de madeira amplo com 3 apoios superiores para consoles e itens.",
            5, 2, PlacementType::Tall, true, false, false, true, false, false, 0,
            Currency::Gold, 500,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "tv_console", "TV & Console",
            "TV 4K conectada ao Xbox Cloud Gaming e console PSBox.",
            5, 2, PlacementType::Tall, true, true, false, false, false, false, 0,
            Currency::Gold, 1450,
            LightEmitterSpec{true, 120, ui::rgba(56, 189, 248, 140)},
            ConsumableSpec{},
            0, {}, {}, 0, 0, {}, ObjectBehavior{TvModel::Combo, {}}
        },
        FurnitureSpec{
            "trophy_wall", "Mural de Troféus",
            "Vitrine iluminada de parede para exibir até 6 troféus conquistados.",
            5, 2, PlacementType::Window, false, true, false, false, false, false, 0,
            Currency::Gold, 2000,
            LightEmitterSpec{true, 110, ui::rgba(250, 204, 21, 120)},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "arcade_kart", "Fliperama Kart",
            "Cabine arcade retrô de corrida com iluminação neon rosa.",
            2, 2, PlacementType::Tall, true, true, false, false, false, true, 0,
            Currency::Gold, 2000,
            LightEmitterSpec{true, 105, ui::rgba(236, 72, 153, 140)},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "fridge", "Frigobar Gamer",
            "Frigobar iluminado com bebidas geladas e espaço no topo para 1 item 1x1.",
            2, 2, PlacementType::Tall, true, true, false, true, false, false, 0,
            Currency::Gold, 2000,
            LightEmitterSpec{true, 80, ui::rgba(34, 197, 94, 120)},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "fridge_slim", "Frigobar Slim",
            "Frigobar estreito 1x2 com porta de vidro iluminada e espaço no topo para 1 item 1x1.",
            1, 2, PlacementType::Tall, true, true, false, true, false, false, 0,
            Currency::Gold, 1200,
            LightEmitterSpec{true, 70, ui::rgba(34, 197, 94, 115)},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "bookshelf", "Estante Retrô",
            "Estante de madeira com livros, discos e colecionáveis.",
            2, 2, PlacementType::Tall, true, false, false, false, false, false, 0,
            Currency::Gold, 450,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "sofa", "Sofá Azul-Grafite",
            "Sofá moderno de 3 lugares em tecido azul-grafite. Rotacionável em 4 direções.",
            5, 2, PlacementType::Floor, true, true, true, false, false, false, 3,
            Currency::Gold, 600,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "sofa_leather", "Sofá Couro Caramelo",
            "Sofá retrô de 3 lugares em couro caramelo com almofadas. Rotacionável em 4 direções.",
            5, 2, PlacementType::Floor, true, true, true, false, false, false, 3,
            Currency::Gold, 900,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "sofa_cream", "Sofá Creme Linho",
            "Sofá minimalista de 3 lugares em linho creme com base em madeira. Rotacionável em 4 direções.",
            5, 2, PlacementType::Floor, true, true, true, false, false, false, 3,
            Currency::Gold, 680,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "counter", "Mesa de Comidas",
            "Mesa ampla de 5 grids para apoiar comidas, plantas e luminárias.",
            5, 2, PlacementType::Floor, true, false, true, true, false, false, 0,
            Currency::Gold, 520,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "table_wood", "Mesa Redonda de Madeira",
            "Mesa redonda 3x2 de madeira maciça estilo loft para decorações 1x1 ou jogos de cartas.",
            3, 2, PlacementType::Floor, true, false, false, true, false, false, 0,
            Currency::Gold, 400,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "table_casino", "Mesa Redonda Cassino",
            "Mesa redonda 3x2 de mogno com aro dourado e feltro personalizável na cor que quiser.",
            3, 2, PlacementType::Floor, true, false, false, true, false, false, 0,
            Currency::Gold, 750,
            LightEmitterSpec{},
            ConsumableSpec{},
            1, "Feltro", "", ui::rgba(0x10, 0xb9, 0x81), 0
        },
        FurnitureSpec{
            "table_neon", "Mesa Redonda Neon",
            "Mesa redonda gamer 3x2 com material e aro de luz neon personalizáveis.",
            3, 2, PlacementType::Floor, true, false, false, true, false, false, 0,
            Currency::Gold, 950,
            LightEmitterSpec{true, 85, ui::rgba(56, 189, 248, 115)},
            ConsumableSpec{},
            2, "Material", "Luz Neon", ui::rgba(0x28, 0x32, 0x46), ui::rgba(0x06, 0xb6, 0xd4)
        },
        FurnitureSpec{
            "stool_wood", "Banqueta de Madeira",
            "Banqueta redonda 1x1 de madeira com almofada personalizável para mesas redondas.",
            1, 1, PlacementType::Floor, true, true, false, false, false, false, 1,
            Currency::Gold, 180,
            LightEmitterSpec{},
            ConsumableSpec{},
            1, "Almofada", "", ui::rgba(0xd6, 0xc7, 0xb2), 0
        },
        FurnitureSpec{
            "stool_casino", "Banqueta Clube Veludo",
            "Banqueta 1x1 baixa com aro dourado e estofado de veludo na cor que escolher.",
            1, 1, PlacementType::Floor, true, true, false, false, false, false, 1,
            Currency::Gold, 280,
            LightEmitterSpec{},
            ConsumableSpec{},
            1, "Estofado", "", ui::rgba(0x10, 0xb9, 0x81), 0
        },
        FurnitureSpec{
            "stool_leather", "Banqueta Cassino Couro",
            "Banqueta 1x1 baixa estofada em couro capitonê com tachas e aro dourados.",
            1, 1, PlacementType::Floor, true, true, false, false, false, false, 1,
            Currency::Gold, 320,
            LightEmitterSpec{},
            ConsumableSpec{},
            1, "Couro", "", ui::rgba(0x4a, 0x30, 0x22), 0
        },
        FurnitureSpec{
            "stool_classic", "Banqueta Madeira Clássica",
            "Banqueta 1x1 de madeira torneada com apoio circular reforçado.",
            1, 1, PlacementType::Floor, true, true, false, false, false, false, 1,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{},
            1, "Assento", "", ui::rgba(0x6b, 0x47, 0x30), 0
        },
        FurnitureSpec{
            "stool_scandi", "Banqueta Escandinava",
            "Banqueta 1x1 leve de madeira clara com almofada macia personalizável.",
            1, 1, PlacementType::Floor, true, true, false, false, false, false, 1,
            Currency::Gold, 250,
            LightEmitterSpec{},
            ConsumableSpec{},
            1, "Almofada", "", ui::rgba(0xd6, 0xc7, 0xb2), 0
        },
        FurnitureSpec{
            "stool_neon", "Banqueta Neon Aro",
            "Banqueta gamer 1x1 com apoio circular, material e aro neon personalizáveis.",
            1, 1, PlacementType::Floor, true, true, false, false, false, false, 1,
            Currency::Gold, 380,
            LightEmitterSpec{},
            ConsumableSpec{},
            2, "Material", "Luz Neon", ui::rgba(0x28, 0x32, 0x46), ui::rgba(0x06, 0xb6, 0xd4)
        },
        FurnitureSpec{
            "stool_cyber", "Banqueta Cyber Barra",
            "Banqueta gamer 1x1 com barra reta, material e faixa neon personalizáveis.",
            1, 1, PlacementType::Floor, true, true, false, false, false, false, 1,
            Currency::Gold, 420,
            LightEmitterSpec{},
            ConsumableSpec{},
            2, "Material", "Luz Neon", ui::rgba(0x28, 0x32, 0x46), ui::rgba(0x8b, 0x5c, 0xf6)
        },
        FurnitureSpec{
            "chair_cafe", "Cadeira Café c/ Encosto",
            "Cadeira 1x1 girável em 4 direções com encosto de ripas e almofada personalizável.",
            1, 1, PlacementType::Floor, true, true, true, false, false, false, 1,
            Currency::Gold, 220,
            LightEmitterSpec{},
            ConsumableSpec{},
            1, "Almofada", "", ui::rgba(0xd6, 0xc7, 0xb2), 0
        },
        FurnitureSpec{
            "chair_lounge", "Cadeira Lounge Veludo",
            "Cadeira 1x1 girável em 4 direções com encosto e assento de veludo personalizáveis.",
            1, 1, PlacementType::Floor, true, true, true, false, false, false, 1,
            Currency::Gold, 350,
            LightEmitterSpec{},
            ConsumableSpec{},
            1, "Veludo", "", ui::rgba(0xdc, 0x26, 0x26), 0
        },
        FurnitureSpec{
            "chair_gamer", "Cadeira Gamer Pro",
            "Cadeira gamer 1x1 girável com rodinhas, material e faixas neon personalizáveis.",
            1, 1, PlacementType::Floor, true, true, true, false, false, false, 1,
            Currency::Gold, 450,
            LightEmitterSpec{},
            ConsumableSpec{},
            2, "Material", "Detalhe", ui::rgba(0x1e, 0x29, 0x3b), ui::rgba(0x06, 0xb6, 0xd4)
        },
        FurnitureSpec{
            "game_uno", "Jogo de UM",
            "Kit de cartas UM para mesas redondas. Gire para escolher modo Dinâmico ou 1P-4P fixo.",
            3, 2, PlacementType::Floor, false, true, true, false, true, true, 0,
            Currency::Gold, 500,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "game_poker", "Jogo de Poker",
            "Kit de Texas Hold'em com fichas para mesas redondas. Gire para Dinâmico ou 1P-4P fixo.",
            3, 2, PlacementType::Floor, false, true, true, false, true, true, 0,
            Currency::Gold, 500,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "game_tcg", "Jogo PSBox TCG",
            "Playmat de duelo TCG para mesas redondas. Gire para Dinâmico/1P/2P em N/S ou L/O.",
            3, 2, PlacementType::Floor, false, true, true, false, true, true, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "table_tcg", "Mesa de TCG",
            "Mesa arcana dedicada ao PSBox TCG com playmat e decks integrados. Interaja para jogar e abrir boosters.",
            3, 2, PlacementType::Floor, true, true, false, false, false, true, 0,
            Currency::Gold, 1200,
            LightEmitterSpec{true, 96, ui::rgba(250, 204, 21, 110)},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "tcg_booster_pack", "Pacote de Booster TCG",
            "Pacote selado Set #01 com 8 cartas de PSBox TCG. Use no Inventário para abrir!",
            1, 1, PlacementType::Floor, false, false, false, false, false, false, 0,
            Currency::Gold, 0,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "plant", "Planta Monstera",
            "Planta Monstera em vaso terracota para o chão ou sobre mesas.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 150,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "plant_snake", "Espada-de-São-Jorge",
            "Planta moderna em vaso de cerâmica branca com suporte de madeira.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 180,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "plant_bonsai", "Bonsai Japonês",
            "Miniatura esculpida de bonsai em bandeja cerâmica azul-escura.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 280,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "lamp", "Luminária Quente",
            "Abajur aconchegante com luz quente para o ambiente.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 220,
            LightEmitterSpec{true, 145, ui::rgba(255, 205, 120, 210)},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "lamp_tripod", "Luminária Tripé",
            "Luminária de chão com tripé de madeira e luz quente aconchegante.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 320,
            LightEmitterSpec{true, 155, ui::rgba(255, 200, 125, 215)},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "lamp_neon", "Luminária Neon RGB",
            "Coluna LED RGB com ciclo dinâmico ou cor fixa vibrante. Interaja com [X] para trocar a cor.",
            1, 1, PlacementType::Floor, true, true, false, false, true, false, 0,
            Currency::Gold, 420,
            LightEmitterSpec{true, 155, ui::rgba(40, 225, 255, 255)},
            ConsumableSpec{},
            1, "Modo / Cor", "", ui::rgba(40, 225, 255), 0
        },
        FurnitureSpec{
            "mini_console", "Mini Videogame",
            "Console retrô compacto para jogar minigames sobre a mesa.",
            1, 1, PlacementType::Floor, true, true, false, false, true, true, 0,
            Currency::Gold, 4800,
            LightEmitterSpec{true, 65, ui::rgba(56, 189, 248, 130)},
            ConsumableSpec{}
        },
        FurnitureSpec{
            kKartCartridgeId, "Cartucho do PSBox Kart",
            "Permite jogar PSBox Kart pelo console do rack enquanto a conta possui o cartucho.",
            1, 1, PlacementType::Floor, false, false, false, false, true, true, 0,
            Currency::Gold, 400,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "console_ps5", "Console PS5",
            "Console next-gen vertical com leitor de disco para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "gamepad_ps5", "Controle DualSense",
            "Controle sem fio branco e preto para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "console_xbox_series_x", "Console Xbox Series X",
            "Console decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "gamepad_xbox_series_x", "Controle Xbox Series X",
            "Controle decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "console_xbox_series_s", "Console Xbox Series S",
            "Console decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "gamepad_xbox_series_s", "Controle Xbox Series S",
            "Controle decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "console_xbox_360", "Console Xbox 360",
            "Console decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "gamepad_xbox_360", "Controle Xbox 360",
            "Controle decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "console_xbox", "Console Xbox",
            "Console decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "gamepad_xbox", "Controle Xbox",
            "Controle decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "console_snes", "Console Super Nintendo",
            "Console decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "gamepad_snes", "Controle Super Nintendo",
            "Controle decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "console_switch", "Nintendo Switch no Dock",
            "Console decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "gamepad_switch", "Controle Joy-Con",
            "Controle decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "console_nintendo_64", "Console Nintendo 64",
            "Console decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "gamepad_nintendo_64", "Controle Nintendo 64",
            "Controle decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "console_mega_drive", "Console Mega Drive",
            "Console decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "gamepad_mega_drive", "Controle Mega Drive",
            "Controle decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "console_gamecube", "Console GameCube",
            "Console decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "gamepad_gamecube", "Controle GameCube",
            "Controle decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "console_ps1", "Console PS1",
            "Console decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "gamepad_ps1", "Controle PlayStation",
            "Controle decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "console_ps2", "Console PS2",
            "Console decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "gamepad_ps2", "Controle DualShock 2",
            "Controle decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "console_ps3", "Console PS3",
            "Console decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "gamepad_ps3", "Controle DualShock 3",
            "Controle decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "console_ps4", "Console PS4",
            "Console decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "gamepad_ps4", "Controle DualShock 4",
            "Controle decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "console_xbox_one", "Console Xbox One",
            "Console decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "gamepad_xbox_one", "Controle Xbox One",
            "Controle decorativo para apoiar no rack ou mesa.",
            1, 1, PlacementType::Floor, true, false, false, false, true, false, 0,
            Currency::Gold, 200,
            LightEmitterSpec{},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "food_pizza", "Pizza Inteira",
            "Pizza quentinha com 6 fatias para compartilhar no loft.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 75,
            LightEmitterSpec{},
            ConsumableSpec{true, 6, "food", ui::rgba(245, 158, 11), "uma fatia de pizza"}
        },
        FurnitureSpec{
            "food_cake", "Bolo Festivo",
            "Bolo confeitado com 5 fatias para celebrar conquistas.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 75,
            LightEmitterSpec{},
            ConsumableSpec{true, 5, "food", ui::rgba(244, 114, 182), "um pedaço de bolo"}
        },
        FurnitureSpec{
            "food_choco", "Chocolates",
            "Caixa de chocolates artesanais com 4 porções.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 50,
            LightEmitterSpec{},
            ConsumableSpec{true, 4, "food", ui::rgba(120, 53, 15), "um chocolate"}
        },
        FurnitureSpec{
            "food_bread", "Cesta de Pães",
            "Cesta de pães frescos com 4 porções.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 50,
            LightEmitterSpec{},
            ConsumableSpec{true, 4, "food", ui::rgba(217, 119, 6), "um pão quentinho"}
        },
        FurnitureSpec{
            "drink_pack", "Pack Bebidas",
            "Pack de refrigerantes gelados com 5 latas.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 50,
            LightEmitterSpec{},
            ConsumableSpec{true, 5, "drink", ui::rgba(56, 189, 248), "um refrigerante"}
        },
        FurnitureSpec{
            "drink_soda_cola", "Pack Refri Cola",
            "Pack com 6 latas de refrigerante cola gelado. Cada uso retira 1 lata do pack.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 50,
            LightEmitterSpec{},
            ConsumableSpec{true, 6, "drink", ui::rgba(220, 38, 38), "um refri cola"}
        },
        FurnitureSpec{
            "drink_soda_orange", "Pack Refri Laranja",
            "Pack com 6 latas de refrigerante sabor laranja. Cada uso retira 1 lata do pack.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 50,
            LightEmitterSpec{},
            ConsumableSpec{true, 6, "drink", ui::rgba(249, 115, 22), "um refri laranja"}
        },
        FurnitureSpec{
            "drink_soda_lime", "Pack Refri Limão",
            "Pack com 6 latas de refrigerante sabor limão. Cada uso retira 1 lata do pack.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 50,
            LightEmitterSpec{},
            ConsumableSpec{true, 6, "drink", ui::rgba(34, 197, 94), "um refri limão"}
        },
        FurnitureSpec{
            "drink_soda_blue", "Pack Refri Cola Azul",
            "Pack com 6 latas de refrigerante cola azul. Cada uso retira 1 lata do pack.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 50,
            LightEmitterSpec{},
            ConsumableSpec{true, 6, "drink", ui::rgba(37, 99, 235), "um refri cola azul"}
        },
        FurnitureSpec{
            "drink_juice_orange", "Pack Suco Laranja",
            "Pack com 6 caixinhas de suco de laranja com canudinho.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 50,
            LightEmitterSpec{},
            ConsumableSpec{true, 6, "drink", ui::rgba(245, 158, 11), "um suco de laranja"}
        },
        FurnitureSpec{
            "drink_juice_grape", "Pack Suco Uva",
            "Pack com 6 caixinhas de suco de uva com canudinho.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 50,
            LightEmitterSpec{},
            ConsumableSpec{true, 6, "drink", ui::rgba(147, 51, 234), "um suco de uva"}
        },
        FurnitureSpec{
            "drink_juice_strawberry", "Pack Suco Morango",
            "Pack com 6 caixinhas de suco de morango com canudinho.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 50,
            LightEmitterSpec{},
            ConsumableSpec{true, 6, "drink", ui::rgba(244, 63, 94), "um suco de morango"}
        },
        FurnitureSpec{
            "drink_juice_tropical", "Pack Suco Tropical",
            "Pack com 6 caixinhas de suco tropical com canudinho.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 50,
            LightEmitterSpec{},
            ConsumableSpec{true, 6, "drink", ui::rgba(250, 204, 21), "um suco tropical"}
        },
        FurnitureSpec{
            "drink_energy_neon", "Pack Energético Neon",
            "Pack com 6 latas de energético neon. Cada uso retira 1 lata do pack.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 60,
            LightEmitterSpec{},
            ConsumableSpec{true, 6, "drink", ui::rgba(74, 222, 128), "um energético neon"}
        },
        FurnitureSpec{
            "drink_energy_silver", "Pack Energético Prata",
            "Pack com 6 latas de energético prata. Cada uso retira 1 lata do pack.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 60,
            LightEmitterSpec{},
            ConsumableSpec{true, 6, "drink", ui::rgba(56, 189, 248), "um energético prata"}
        },
        FurnitureSpec{
            "drink_energy_volt", "Pack Energético Volt",
            "Pack com 6 latas de energético volt. Cada uso retira 1 lata do pack.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 60,
            LightEmitterSpec{},
            ConsumableSpec{true, 6, "drink", ui::rgba(99, 102, 241), "um energético volt"}
        },
        FurnitureSpec{
            "drink_energy_blaze", "Pack Energético Blaze",
            "Pack com 6 latas de energético blaze. Cada uso retira 1 lata do pack.",
            1, 1, PlacementType::Floor, false, true, false, false, true, false, 0,
            Currency::Gold, 60,
            LightEmitterSpec{},
            ConsumableSpec{true, 6, "drink", ui::rgba(239, 68, 68), "um energético blaze"}
        },
        FurnitureSpec{
            "rug_blue", "Tapete Lounge Azul",
            "Tapete amplo (9x5 grids, giratório e sobreponível) com cores personalizáveis.",
            9, 5, PlacementType::Rug, false, false, true, false, false, false, 0,
            Currency::Gold, 400,
            LightEmitterSpec{},
            ConsumableSpec{},
            1, "Tecido", "", ui::rgba(0x2b, 0x4c, 0x7e), 0
        },
        FurnitureSpec{
            "rug_emerald", "Tapete Neon Luxo",
            "Tapete premium (5x4 grids, giratório e sobreponível) com cores personalizáveis.",
            5, 4, PlacementType::Rug, false, false, true, false, false, false, 0,
            Currency::Gold, 400,
            LightEmitterSpec{},
            ConsumableSpec{},
            1, "Tecido", "", ui::rgba(0x10, 0xb9, 0x81), 0
        },
        FurnitureSpec{
            "window_city", "Janela Skyline",
            "Janela panorâmica com vista noturna da cidade. Interaja para abrir ou fechar cortina/persiana.",
            3, 2, PlacementType::Window, false, true, false, false, false, false, 0,
            Currency::Gold, 800,
            LightEmitterSpec{true, 105, ui::rgba(125, 211, 252, 110)},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "window_rain", "Janela Chuva Lo-Fi",
            "Janela aconchegante com chuva suave e brilho violeta. Interaja para abrir ou fechar cortina/persiana.",
            3, 2, PlacementType::Window, false, true, false, false, false, false, 0,
            Currency::Gold, 950,
            LightEmitterSpec{true, 110, ui::rgba(167, 139, 250, 115)},
            ConsumableSpec{}
        },
        FurnitureSpec{
            "neon_sign", "Placa Neon PSBox",
            "Letreiro neon decorativo PSBox para a parede do fundo.",
            3, 2, PlacementType::Window, false, false, false, false, false, false, 0,
            Currency::Gold, 480,
            LightEmitterSpec{true, 115, ui::rgba(74, 222, 128, 145)},
            ConsumableSpec{}
        }
    };
    return kCatalog;
}



namespace {
std::map<std::string, FurnitureSpec> cabinets;
std::map<std::string, json::Value> records;
std::map<std::string, FurnitureSpec> g_dynamicFurniture;
std::vector<AvatarOptionSpec> g_dynamicAvatarOptions;
std::map<std::string, std::string> g_dynamicSpriteHashes;
std::map<std::string, int64_t> g_dynamicRevisions;
// Store persistent dynamic strings so FurnitureSpec::id/name/description pointers remain valid.
std::map<std::string, std::tuple<std::string, std::string, std::string>> g_dynamicOptionStrings;
}

const std::map<std::string, FurnitureSpec>& arcadeFurniture() { return cabinets; }
const std::map<std::string, FurnitureSpec>& dynamicFurniture() { return g_dynamicFurniture; }
const std::vector<AvatarOptionSpec>& dynamicAvatarOptions() { return g_dynamicAvatarOptions; }

std::string dynamicSpriteHash(const std::string& spriteName) {
    auto it = g_dynamicSpriteHashes.find(spriteName);
    return it == g_dynamicSpriteHashes.end() ? std::string{} : it->second;
}

bool isDefaultHolidayLockedOffline(const std::string& category, const std::string& id, int64_t nowEpochOverride) {
    // 2026-12-24 00:00:00 -03:00 (Brasilia time)
    constexpr int64_t kChristmas2026Start = 1798081200;
    const int64_t now = (nowEpochOverride >= 0) ? nowEpochOverride : static_cast<int64_t>(std::time(nullptr));
    if (now >= kChristmas2026Start) return false;
    return (category == "outfit" && id == "costume_santa") ||
           (category == "accessory" && id == "santa_beard");
}

void updateDynamicCatalog(const json::Value& items) {
    if (!items.isArray()) return;
    for (const auto& row : items.items()) {
        if (!row.isObject()) continue;
        const std::string key = row["key"].str();
        const std::string kind = row["kind"].str();
        const std::string itemId = row["itemId"].str();
        const std::string name = row["name"].str();
        const int64_t rev = row["revision"].asInt(0);
        const int price = static_cast<int>(row["price"].asInt(0));
        if (key.empty() || itemId.empty() || name.empty() || price < 1 || price > 100000) continue;
        if (rev > 0 && g_dynamicRevisions.count(key) && rev < g_dynamicRevisions[key]) continue;
        g_dynamicRevisions[key] = rev;

        if (row["sprites"].isObject()) {
            for (const auto& [sname, sval] : row["sprites"].members()) {
                const std::string h = sval.str();
                if (h.size() == 64) {
                    g_dynamicSpriteHashes[sname] = h;
                }
            }
        }

        if (kind == "furniture") {
            const std::string cat = row["meta"]["category"].str();
            const bool wallMounted = row["meta"]["wallMounted"].asBool(false);
            const bool walkable = row["meta"]["walkable"].asBool(false);
            FurnitureSpec spec{};
            spec.id = itemId;
            spec.name = name;
            spec.description = row["description"].str();
            spec.w = std::clamp(static_cast<int>(row["meta"]["w"].asInt(1)), 1, 6);
            spec.h = std::clamp(static_cast<int>(row["meta"]["h"].asInt(1)), 1, 6);
            spec.placement = wallMounted ? PlacementType::Window : (walkable ? PlacementType::Rug : PlacementType::Floor);
            spec.collides = !walkable && !wallMounted;
            spec.rotatable = row["meta"]["rotatable"].asBool(false);
            spec.isMinigame = (cat == "minigame");
            spec.price = price;
            spec.currency = Currency::Gold;
            g_dynamicFurniture[itemId] = std::move(spec);
        } else if (kind == "outfit" || kind == "accessory" || kind == "hair" ||
                   kind == "eye" || kind == "pants" || kind == "shoe") {
            const std::string desc = row["description"].str();
            AvatarOptionSpec opt{itemId, kind, name, desc, Currency::Gold, price, false};
            auto it = std::find_if(g_dynamicAvatarOptions.begin(), g_dynamicAvatarOptions.end(),
                                   [&](const AvatarOptionSpec& existing) {
                                       return existing.category == kind && existing.id == itemId;
                                   });
            if (it != g_dynamicAvatarOptions.end()) {
                *it = std::move(opt);
            } else {
                g_dynamicAvatarOptions.push_back(std::move(opt));
            }
        }
    }
}

const json::Value& arcadeRecord(const std::string& id) {
    static const json::Value empty;
    auto record = records.find(id);
    return record == records.end() ? empty : record->second;
}

void updateArcadeCatalog(const json::Value& items) {
    for (const auto& [id, row] : items.members()) {
        if (!id.starts_with("cab_") || id.size() != 20 ||
            row["revision"].asInt() <= arcadeRecord(id)["revision"].asInt() ||
            row["name"].str().empty() || row["cabinet"].str().size() != 64 ||
            row["sprites"].str().size() != 64 || row["price"].asInt() < 1 ||
            row["price"].asInt() > 100000 || !arcade::Definition::parse(row)) continue;
        auto spec = *findFurnitureSpec("arcade_kart");
        spec.id = id;
        spec.name = row["name"].str();
        spec.description = "Fliperama · " + spec.name;
        spec.price = static_cast<int>(row["price"].asInt());
        cabinets[id] = std::move(spec);
        records[id] = row;
    }
}

bool isWallTvId(const std::string& id) {
    const auto* spec=findFurnitureSpec(id);
    return spec && spec->behavior.wall();
}

const FurnitureSpec* findFurnitureSpec(const std::string& id) {
    if (id=="tv_oled") return findFurnitureSpec("tv_wall");
#ifdef XC_LOFT_STUDIO
    extern const FurnitureSpec* studioSpec(const std::string&);
    if (auto* draft = studioSpec(id)) return draft;
#endif
    if (id.starts_with("cab_")) {
        const auto it = cabinets.find(id);
        return it == cabinets.end() ? nullptr : &it->second;
    }
    if (const auto dynIt = g_dynamicFurniture.find(id); dynIt != g_dynamicFurniture.end()) {
        return &dynIt->second;
    }
    static const std::unordered_map<std::string, const FurnitureSpec*> kCatalogIndex = [] {
        const auto& catalog = furnitureCatalog();
        std::unordered_map<std::string, const FurnitureSpec*> index;
        index.reserve(catalog.size());
        for (const auto& spec : catalog) index.emplace(spec.id, &spec);
        return index;
    }();
    const auto it = kCatalogIndex.find(id);
    return it == kCatalogIndex.end() ? nullptr : it->second;
}

std::pair<int, int> rotatedItemDims(const std::string& catalogId, int rot) {
    const FurnitureSpec* spec = findFurnitureSpec(catalogId);
    if (!spec) return {1, 1};
    const int normRot = normalizeRot(rot);
    if (spec->rotatable && (normRot % 2 != 0)) {
        return {spec->h, spec->w};
    }
    return {spec->w, spec->h};
}

SeatWorldPos sofaSeatWorldPos(const PlacedItem& sofaItem, int slotIdx) {
    const int normRot = normalizeRot(sofaItem.rot);
    const FurnitureSpec* spec = findFurnitureSpec(sofaItem.catalogId);
    const int seats = (spec && spec->seatCount > 0) ? spec->seatCount : 3;
    const int slot = std::clamp(slotIdx, 0, seats - 1);

    int w = spec ? spec->w : 5;
    int h = spec ? spec->h : 2;
    if ((!spec || spec->rotatable) && (normRot % 2 != 0)) {
        std::swap(w, h);
    }

#ifdef XC_LOFT_STUDIO
    extern bool studioSeat(const PlacedItem&, int, SeatWorldPos&);
    SeatWorldPos edited;
    if (studioSeat(sofaItem, slot, edited)) return edited;
#endif
    SeatWorldPos out;
    out.facing = static_cast<Facing>(normRot);

    // Cushions scale proportionally (~0.785x) around the sofa footprint center to match rescaled sofa sprites
    constexpr float kSofaScale = 0.785f;
    if (normRot == 0 || normRot == 2) {
        const float rawFrac = (static_cast<float>(slot + 1) / static_cast<float>(seats + 1)) - 0.5f;
        const float offsetX = (0.5f + rawFrac * kSofaScale) * static_cast<float>(w);
        const float cushionY = (normRot == 0) ? 1.25f : 1.31f;
        out.x = (static_cast<float>(sofaItem.tx) + offsetX) * static_cast<float>(kTileSize);
        out.y = (static_cast<float>(sofaItem.ty) + std::min(static_cast<float>(h) - 0.25f, cushionY)) *
                static_cast<float>(kTileSize);
    } else {
        // Vertical 2x5 sofa has rendered span [1.09 .. 4.82] tiles -> cushions centered around ~3.03 tiles
        const float centerFrac = 0.605f;
        const float rawFrac = (static_cast<float>(slot + 1) / static_cast<float>(seats + 1)) - 0.5f;
        const float offsetY = (centerFrac + rawFrac * 0.72f) * static_cast<float>(h);
        const float seatShiftX = (normRot == 1) ? 0.08f : -0.08f;
        out.x = (static_cast<float>(sofaItem.tx) + static_cast<float>(w) * 0.5f + seatShiftX) *
                static_cast<float>(kTileSize);
        out.y = (static_cast<float>(sofaItem.ty) + offsetY) * static_cast<float>(kTileSize);
    }
    return out;
}

StoolTuckTiles computeStoolTuckTiles(const PlacedItem& item, const LoftMap& map) {
    StoolTuckTiles out{};
    if (item.onSurface) return out;
    const bool isChair = isChairId(item.catalogId);
    for (const PlacedItem& tbl : map.placedItems()) {
        if (tbl.onSurface || !(isRoundTableId(tbl.catalogId) || tbl.catalogId == "table_tcg")) continue;
        const auto [tw, th] = rotatedItemDims(tbl.catalogId, tbl.rot);
        if (item.tx >= tbl.tx && item.tx < tbl.tx + tw && item.ty == tbl.ty - 1) {
            out.dy = isChair ? 0.56f : 0.60f;   // North: tucks behind back tabletop rim
            return out;
        }
        if (item.tx >= tbl.tx && item.tx < tbl.tx + tw && item.ty == tbl.ty + th) {
            out.dy = isChair ? 0.34f : 0.30f;   // South: nestled between front table legs
            return out;
        }
        if (item.ty >= tbl.ty && item.ty < tbl.ty + th && item.tx == tbl.tx - 1) {
            out.dx = isChair ? -0.08f : -0.03f;
            out.dy = (item.ty == tbl.ty) ? 0.92f : -0.08f;
            return out;
        }
        if (item.ty >= tbl.ty && item.ty < tbl.ty + th && item.tx == tbl.tx + tw) {
            out.dx = isChair ? 0.08f : 0.03f;
            out.dy = (item.ty == tbl.ty) ? 0.92f : -0.08f;
            return out;
        }
    }
    return out;
}

WorldColliderShape computeItemWorldCollider(const PlacedItem& item, const LoftMap& map) {
    if (item.onSurface) return {};
    const FurnitureSpec* spec = findFurnitureSpec(item.catalogId);
    if (!spec || !spec->collides) return {};

    const float tw = static_cast<float>(map.tileWidth() > 0 ? map.tileWidth() : kTileSize);
    const float th = static_cast<float>(map.tileHeight() > 0 ? map.tileHeight() : kTileSize);
    const auto [iw, ih] = rotatedItemDims(item.catalogId, item.rot);
    const std::string& id = item.catalogId;
    const float footCx = (static_cast<float>(item.tx) + static_cast<float>(iw) * 0.5f) * tw;
    const float footBotY = static_cast<float>(item.ty + ih) * th;

    // 1a. Rectangular PSBox TCG 3x2 table (96x64 world px solid rectangular tabletop & legs, full chibi shoulder clearance)
    if (id == "table_tcg") {
        const float halfW = static_cast<float>(iw) * tw * 0.500f; // 48.0 world px (+ 13.5 avatar halfW = 61.5 px side stop)
        const float topY = static_cast<float>(item.ty) * th + 2.0f;
        const float botY = footBotY - 2.0f;
        return {true, false, footCx - halfW, topY, footCx + halfW, botY};
    }

    // 1b. Round tables (3x2): full 2.5D AABB preventing corner/side torso slicing behind the 96px tabletop
    if (isRoundTableId(id)) {
        const float halfW = 50.0f; // + 13.5 avatar halfW = 63.5 px side stop (zero tabletop overlap & keeps 8.5 tile corridor open)
        const float topY = static_cast<float>(item.ty) * th - 1.5f;
        const float botY = footBotY - 2.0f;
        return {true, false, footCx - halfW, topY, footCx + halfW, botY};
    }

    // 2. Single-tile stools & chairs: compact 18x14 world px ellipse centered at actual tucked visual position!
    if (isSingleSeatId(id)) {
        const StoolTuckTiles tuck = computeStoolTuckTiles(item, map);
        const float cx = (static_cast<float>(item.tx) + 0.5f + tuck.dx) * tw;
        const float cy = (static_cast<float>(item.ty) + 0.78f + tuck.dy) * th;
        return {true, true, cx, cy, 0.28f * tw, 0.22f * th}; // 9.0 x 7.0 semi-axes -> 18x14 world px
    }

    // 3. Floor lamps (lamp, lamp_tripod, lamp_neon): compact 14x11 base disk accounting for ty==2 / ty==3 wallSnug!
    if (isLampId(id)) {
        float baseBotY = footBotY;
        if (item.ty == 2) {
            baseBotY = 2.82f * th;
        } else if (item.ty == 3) {
            baseBotY = footBotY - 0.24f * th;
        }
        return {true, true, footCx, baseBotY - 0.16f * th, 0.22f * tw, 0.17f * th}; // ~14x11 world px
    }

    // 4. Floor plants: compact 18x14 pot base accounting for wallSnug!
    if (isPlantId(id)) {
        const float snug = (item.ty == 3) ? (0.24f * th) : 0.0f;
        const float potCy = (footBotY - snug) - 0.20f * th;
        return {true, true, footCx, potCy, 0.28f * tw, 0.22f * th}; // ~18x14 world px
    }

    // 5. Sofas (horizontal 5x2 and vertical 2x5): AABB including full chibi shoulder clearance on armrests
    if (isSofaId(id)) {
        const int normRot = normalizeRot(item.rot);
        if (normRot % 2 == 0) {
            const float halfW = static_cast<float>(iw) * tw * 0.422f; // 67.5 world px (+ 13.5 = 81.0 > 62.8 + 18)
            const float botY = footBotY - 0.06f * th;
            const float topY = botY - 1.30f * th;
            return {true, false, footCx - halfW, topY, footCx + halfW, botY - 1.5f};
        } else {
            const float halfW = static_cast<float>(iw) * tw * 0.469f; // 30.0 world px (+ 13.5 = 43.5 > 25.1 + 18)
            const float botY = footBotY - 0.18f * th;
            const float topY = static_cast<float>(item.ty) * th + 1.28f * th; // leaves top row walkable!
            return {true, false, footCx - halfW, topY, footCx + halfW, botY - 1.5f};
        }
    }

    // 6. TV Rack & TV Console (5x2, rescaled to ~124x44 world px with wallSnug)
    if (id == "tv_rack" || id == "tv_console") {
        const float snug = (item.ty > 0 && item.ty <= 2) ? 0.48f : 0.18f;
        const float botY = footBotY - snug * th;
        const float topY = (item.ty <= 2) ? (2.55f * th) : (botY - 1.08f * th);
        const float halfW = 2.08f * tw; // 66.5 world px (+ 13.5 = 80.0 > 62.0 + 18)
        return {true, false, footCx - halfW, topY, footCx + halfW, botY - 1.5f};
    }

    // 7. Counter (5x2 or 2x5)
    if (id == "counter") {
        const int normRot = normalizeRot(item.rot);
        if (normRot % 2 == 0) {
            const float halfW = static_cast<float>(iw) * tw * 0.457f;
            const float botY = footBotY - 0.14f * th;
            return {true, false, footCx - halfW, botY - 1.16f * th, footCx + halfW, botY - 1.5f};
        } else {
            const float halfW = static_cast<float>(iw) * tw * 0.484f; // 31.0 world px (+ 13.5 = 44.5 > 26.3 + 18)
            const float botY = footBotY - 0.12f * th;
            const float topY = static_cast<float>(item.ty) * th + 0.42f * th;
            return {true, false, footCx - halfW, topY, footCx + halfW, botY - 1.5f};
        }
    }

    // 8. Fridges, Arcade Kart & Bookshelf (Tall wall-snug cabinets with side shoulder clearance)
    if (id == "fridge") {
        const float snug = (item.ty > 0 && item.ty <= 2) ? 0.45f : 0.16f;
        const float botY = footBotY - snug * th;
        const float topY = (item.ty <= 2) ? (2.55f * th) : (botY - 1.12f * th);
        const float halfW = 1.05f * tw; // 33.6 world px (+ 13.5 = 47.1 > 29.0 + 18)
        return {true, false, footCx - halfW, topY, footCx + halfW, botY - 1.5f};
    }
    if (id == "fridge_slim") {
        const float snug = (item.ty > 0 && item.ty <= 2) ? 0.45f : 0.16f;
        const float botY = footBotY - snug * th;
        const float topY = (item.ty <= 2) ? (2.55f * th) : (botY - 1.06f * th);
        const float halfW = 0.69f * tw; // 22.1 world px (+ 13.5 = 35.6 > 17.6 + 18)
        return {true, false, footCx - halfW, topY, footCx + halfW, botY - 1.5f};
    }
    if (id == "arcade_kart" || id.starts_with("cab_")) {
        const float snug = (item.ty > 0 && item.ty <= 2) ? 0.36f : 0.12f;
        const float botY = footBotY - snug * th;
        const float topY = (item.ty <= 2) ? (2.55f * th) : (botY - 1.12f * th);
        const float halfW = 0.91f * tw; // 29.1 world px (+ 13.5 = 42.6 > 24.2 + 18)
        return {true, false, footCx - halfW, topY, footCx + halfW, botY - 1.5f};
    }
    if (id == "bookshelf") {
        const float snug = (item.ty > 0 && item.ty <= 2) ? 0.42f : 0.16f;
        const float botY = footBotY - snug * th;
        const float topY = (item.ty <= 2) ? (2.55f * th) : (botY - 1.10f * th);
        const float halfW = 1.00f * tw; // 32.0 world px (+ 13.5 = 45.5 > 27.5 + 18)
        return {true, false, footCx - halfW, topY, footCx + halfW, botY - 1.5f};
    }

    // Fallback compact AABB (e.g. floor mini_console)
    const float padX = std::min(5.0f, static_cast<float>(iw) * tw * 0.16f);
    const float padY = std::min(5.0f, static_cast<float>(ih) * th * 0.18f);
    return {true, false,
            static_cast<float>(item.tx) * tw + padX,
            static_cast<float>(item.ty) * th + padY,
            static_cast<float>(item.tx + iw) * tw - padX,
            footBotY - padY};
}

std::string LoftMap::gameAtSeat(const PlacedItem& seat) const {
    const auto* game = gameItemAtSeat(seat);
    if (!game) return {};
    return game->catalogId == "table_tcg" ? "game_tcg" : game->catalogId;
}

const PlacedItem* LoftMap::gameItemAtSeat(const PlacedItem& seat) const {
    if (!isSingleSeatId(seat.catalogId)) return {};
    for (const auto& table : placedItems_) {
        if (!isRoundTableId(table.catalogId) && table.catalogId != "table_tcg") continue;
        const auto [w, h] = rotatedItemDims(table.catalogId, table.rot);
        const int dx = std::max({table.tx - seat.tx, seat.tx - (table.tx + w - 1), 0});
        const int dy = std::max({table.ty - seat.ty, seat.ty - (table.ty + h - 1), 0});
        if (dx + dy != 1) continue;
        if (table.catalogId == "table_tcg") return &table;
        if (const auto* game = findCardGameOnTable(table.uid)) return game;
    }
    return {};
}

std::string interactionPromptLabel(const PlacedItem& item, const LoftMap& map) {
    if (!map.gameAtSeat(item).empty()) return loftText("Sentar na cadeira");
    if (isWindowId(item.catalogId)) {
        const std::string& dec = map.roomStyle().windowDecor;
        if (dec == "blinds") {
            return item.closed ? "Abrir Persiana" : "Fechar Persiana";
        }
        return loftText(item.closed ? "Abrir Cortina" : "Fechar Cortina");
    }
    if (item.catalogId == "table_tcg") {
        return "PSBox TCG";
    }
    if (const FurnitureSpec* spec = findFurnitureSpec(item.catalogId)) {
        return loftText(spec->name);
    }
    return item.catalogId;
}

const std::vector<SurfaceOptionSpec>& floorPatternsCatalog() {
    static const std::vector<SurfaceOptionSpec> kFloors = {
        SurfaceOptionSpec{"planks", "floor", "Tábuas de Madeira", "Piso clássico de tábuas corridas.", Currency::Gold, 0, true},
        SurfaceOptionSpec{"herringbone", "floor", "Espinha de Peixe", "Assoalho em padrão espinha de peixe.", Currency::Gold, 200, false},
        SurfaceOptionSpec{"checker", "floor", "Xadrez Clássico", "Piso quadriculado estilo arcade.", Currency::Gold, 200, false},
        SurfaceOptionSpec{"tatami", "floor", "Tatame Zen", "Esteiras de tatame trançado.", Currency::Gold, 200, false},
        SurfaceOptionSpec{"slate", "floor", "Ardósia Escura", "Pedra de ardósia elegante e minimalista.", Currency::Gold, 200, false}
    };
    return kFloors;
}

const std::vector<SurfaceOptionSpec>& wallPatternsCatalog() {
    static const std::vector<SurfaceOptionSpec> kWalls = {
        SurfaceOptionSpec{"solid", "wall", "Pintura Lisa", "Acabamento liso e uniforme.", Currency::Gold, 0, true},
        SurfaceOptionSpec{"brick", "wall", "Tijolinho", "Parede rústica de tijolos aparentes.", Currency::Gold, 200, false},
        SurfaceOptionSpec{"woodSlat", "wall", "Ripado de Madeira", "Painel acústico de ripas de madeira.", Currency::Gold, 200, false},
        SurfaceOptionSpec{"stripes", "wall", "Listras Verticais", "Papel de parede listrado moderno.", Currency::Gold, 200, false},
        SurfaceOptionSpec{"cyberGrid", "wall", "Grade Cyber", "Parede futurista com grade luminosa.", Currency::Gold, 200, false}
    };
    return kWalls;
}

const std::vector<SurfaceOptionSpec>& windowDecorsCatalog() {
    static const std::vector<SurfaceOptionSpec> kDecors = {
        SurfaceOptionSpec{"none", "winDecor", "Sem Cortina", "Moldura limpa sem adornos.", Currency::Gold, 0, true},
        SurfaceOptionSpec{"curtains", "winDecor", "Cortinas", "Cortinas laterais de tecido suave.", Currency::Gold, 200, false},
        SurfaceOptionSpec{"blinds", "winDecor", "Persianas", "Persianas horizontais ajustáveis.", Currency::Gold, 200, false},
        SurfaceOptionSpec{"fairy", "winDecor", "Pisca-Pisca Lo-Fi", "Luzes decorativas ao redor das janelas.", Currency::Gold, 200, false}
    };
    return kDecors;
}

const SurfaceOptionSpec* findSurfaceOption(const std::string& kind, const std::string& id) {
    const std::vector<SurfaceOptionSpec>* list = nullptr;
    if (kind == "floor") list = &floorPatternsCatalog();
    else if (kind == "wall") list = &wallPatternsCatalog();
    else if (kind == "winDecor") list = &windowDecorsCatalog();
    if (!list) return nullptr;

    for (const auto& opt : *list) {
        if (opt.id == id) return &opt;
    }
    return nullptr;
}

const std::array<OutfitPresetColor, 16>& outfitPresetPalette() {
    static constexpr std::array<OutfitPresetColor, 16> kPalette = {{
        {"Madeira Quente", ui::rgba(0x6b, 0x47, 0x30)},
        {"Ardósia Escura", ui::rgba(0x28, 0x32, 0x46)},
        {"Carvalho Mel", ui::rgba(0xa1, 0x6c, 0x3b)},
        {"Nogueira", ui::rgba(0x4a, 0x30, 0x22)},
        {"Cinza Urbano", ui::rgba(0x64, 0x74, 0x8b)},
        {"Grafite", ui::rgba(0x1e, 0x29, 0x3b)},
        {"Branco Neve", ui::rgba(0xe2, 0xe8, 0xf0)},
        {"Creme Areia", ui::rgba(0xd6, 0xc7, 0xb2)},
        {"Azul Royal", ui::rgba(0x3b, 0x82, 0xf6)},
        {"Ciano Neon", ui::rgba(0x06, 0xb6, 0xd4)},
        {"Verde Esmeralda", ui::rgba(0x10, 0xb9, 0x81)},
        {"Verde Oliva", ui::rgba(0x4d, 0x7c, 0x0f)},
        {"Vermelho Rubi", ui::rgba(0xdc, 0x26, 0x26)},
        {"Laranja Terracota", ui::rgba(0xea, 0x58, 0x0c)},
        {"Dourado Ambar", ui::rgba(0xf5, 0x9e, 0x0b)},
        {"Roxo Violeta", ui::rgba(0x8b, 0x5c, 0xf6)},
    }};
    return kPalette;
}

const std::array<OutfitPresetColor, 16>& neonLampPresetPalette() {
    static constexpr std::array<OutfitPresetColor, 16> kNeonPalette = {{
        {"Roxo Neon", ui::rgba(168, 55, 255)},
        {"Rosa Magenta", ui::rgba(255, 42, 185)},
        {"Ciano Neon", ui::rgba(24, 232, 255)},
        {"Azul Elétrico", ui::rgba(45, 110, 255)},
        {"Verde Neon", ui::rgba(34, 242, 118)},
        {"Amarelo Âmbar", ui::rgba(255, 184, 28)},
        {"Vermelho Laser", ui::rgba(255, 38, 68)},
        {"Branco Frio", ui::rgba(224, 242, 255)},
        {"Laranja Solar", ui::rgba(255, 108, 24)},
        {"Violeta Cyber", ui::rgba(124, 58, 237)},
        {"Turquesa Laser", ui::rgba(20, 224, 186)},
        {"Verde Lima", ui::rgba(148, 255, 42)},
        {"Coral Neon", ui::rgba(255, 86, 118)},
        {"Índigo Profundo", ui::rgba(82, 92, 255)},
        {"Ouro Quente", ui::rgba(255, 214, 92)},
        {"Lavanda Suave", ui::rgba(216, 168, 255)},
    }};
    return kNeonPalette;
}

const std::array<OutfitPresetColor, 16>& rugPresetPalette() {
    static constexpr std::array<OutfitPresetColor, 16> kRugPalette = {{
        {"Vermelho Carmim", ui::rgba(0xb9, 0x1c, 0x1c)},
        {"Verde Esmeralda", ui::rgba(0x05, 0x96, 0x69)},
        {"Azul Marinho", ui::rgba(0x1e, 0x3a, 0x8a)},
        {"Mostarda Dourado", ui::rgba(0xd9, 0x77, 0x06)},
        {"Roxo Ametista", ui::rgba(0x6d, 0x28, 0xd9)},
        {"Cinza Grafite", ui::rgba(0x33, 0x41, 0x55)},
        {"Creme Areia", ui::rgba(0xd6, 0xc7, 0xb2)},
        {"Rosa Antigo", ui::rgba(0xbe, 0x5b, 0x7b)},
        {"Terracota", ui::rgba(0xc2, 0x41, 0x0c)},
        {"Azul Petróleo", ui::rgba(0x0f, 0x76, 0x6e)},
        {"Verde Musgo", ui::rgba(0x3f, 0x62, 0x12)},
        {"Vinho Borgonha", ui::rgba(0x7f, 0x1d, 0x1d)},
        {"Marrom Cacau", ui::rgba(0x5c, 0x3a, 0x21)},
        {"Azul Celeste", ui::rgba(0x25, 0x63, 0xeb)},
        {"Cinza Prata", ui::rgba(0x94, 0xa3, 0xb8)},
        {"Carvão Noite", ui::rgba(0x18, 0x1f, 0x2c)},
    }};
    return kRugPalette;
}

const std::array<OutfitPresetColor, 16>& furniturePresetPaletteForItem(const std::string& catalogId) {
    if (catalogId == "lamp_neon") return neonLampPresetPalette();
    if (isRugId(catalogId)) return rugPresetPalette();
    return outfitPresetPalette();
}

bool isStandardFurniturePresetColor(const std::string& catalogId, ui::Color color, std::string* outName) {
    const uint32_t rgb = color & 0x00FFFFFFu;
    for (const auto& sw : furniturePresetPaletteForItem(catalogId)) {
        if ((sw.color & 0x00FFFFFFu) == rgb) {
            if (outName) *outName = sw.name;
            return true;
        }
    }
    if (LoftMap::isStandardOutfitPresetColor(color, outName)) {
        return true;
    }
    return false;
}

std::string formatRgbHexKey(ui::Color c) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X",
                  static_cast<unsigned>(c & 0xFFu),
                  static_cast<unsigned>((c >> 8) & 0xFFu),
                  static_cast<unsigned>((c >> 16) & 0xFFu));
    return std::string(buf);
}

ui::Color parseRgbHexColor(const std::string& hex) {
    if (hex.size() != 7 || hex[0] != '#') return 0;
    auto hexVal = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
        if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
        return -1;
    };
    int vals[6];
    for (int i = 0; i < 6; ++i) {
        vals[i] = hexVal(hex[static_cast<size_t>(i + 1)]);
        if (vals[i] < 0) return 0;
    }
    const uint8_t r = static_cast<uint8_t>((vals[0] << 4) | vals[1]);
    const uint8_t g = static_cast<uint8_t>((vals[2] << 4) | vals[3]);
    const uint8_t b = static_cast<uint8_t>((vals[4] << 4) | vals[5]);
    return ui::rgba(r, g, b, 255);
}

std::string encodeFurnitureVariantKey(const std::string& catalogId, ui::Color primaryColor,
                                      ui::Color secondaryColor, int usesLeft) {
    const FurnitureSpec* spec = findFurnitureSpec(catalogId);
    const bool hasUses = spec && spec->consumable.enabled &&
                         usesLeft >= 0 && usesLeft < spec->consumable.maxUses;

    std::string suffix;
    if (primaryColor != 0 || secondaryColor != 0) {
        if (secondaryColor == 0) {
            suffix = formatRgbHexKey(primaryColor);
        } else {
            const std::string p1 = (primaryColor != 0) ? formatRgbHexKey(primaryColor) : "-";
            const std::string p2 = formatRgbHexKey(secondaryColor);
            suffix = p1 + ":" + p2;
        }
    }
    if (hasUses) {
        if (!suffix.empty()) suffix += ":";
        suffix += "u" + std::to_string(usesLeft);
    }
    if (suffix.empty()) return catalogId;
    return catalogId + "@" + suffix;
}

bool decodeFurnitureVariantKey(const std::string& key, std::string& outCatalogId,
                               ui::Color& outPrimaryColor, ui::Color& outSecondaryColor,
                               int* outUsesLeft) {
    outPrimaryColor = 0;
    outSecondaryColor = 0;
    if (outUsesLeft) *outUsesLeft = -1;
    const size_t atPos = key.find('@');
    if (atPos == std::string::npos) {
        outCatalogId = key;
        return !outCatalogId.empty();
    }
    outCatalogId = key.substr(0, atPos);
    const std::string rest = key.substr(atPos + 1);
    int colorSlot = 0;
    size_t start = 0;
    while (start <= rest.size()) {
        const size_t colonPos = rest.find(':', start);
        const std::string tok = (colonPos == std::string::npos)
                                    ? rest.substr(start)
                                    : rest.substr(start, colonPos - start);
        int parsedUses = -1;
        if (tok.size() >= 2 && tok[0] == 'u' &&
            parseNonNegInt(std::string_view(tok).substr(1), parsedUses)) {
            if (outUsesLeft) *outUsesLeft = parsedUses;
        } else {
            if (colorSlot == 0) {
                if (!tok.empty() && tok != "-") outPrimaryColor = parseRgbHexColor(tok);
            } else if (colorSlot == 1) {
                if (!tok.empty() && tok != "-") outSecondaryColor = parseRgbHexColor(tok);
            }
            ++colorSlot;
        }
        if (colonPos == std::string::npos) break;
        start = colonPos + 1;
    }
    return !outCatalogId.empty();
}

int furnitureCustomColorPrice(const FurnitureSpec& spec, ui::Color primaryColor, ui::Color secondaryColor, int basePrice) {
    const int price = basePrice >= 0 ? basePrice : spec.price;
    if (spec.colorChannels <= 0 || price <= 0) return price;
    const bool custom1 = (primaryColor != 0 && !isStandardFurniturePresetColor(spec.id, primaryColor));
    const bool custom2 = (spec.colorChannels >= 2 && secondaryColor != 0 &&
                          !isStandardFurniturePresetColor(spec.id, secondaryColor));
    if (custom1 || custom2) {
        return price + std::max(1, price / 2);
    }
    return price;
}

const std::vector<AvatarOptionSpec>& avatarOptionsCatalog() {
    static const std::vector<AvatarOptionSpec> kOptions = {
        // Hair
        AvatarOptionSpec{"short", "hair", "Curto", "Corte clássico curto.", Currency::Gold, 0, true},
        AvatarOptionSpec{"bob", "hair", "Chanel", "Corte médio arredondado.", Currency::Gold, 0, true},
        AvatarOptionSpec{"spiky", "hair", "Espetado", "Cabelo arrepiado estilo anime.", Currency::Gold, 100, false},
        AvatarOptionSpec{"bald", "hair", "Careca", "Visual totalmente raspado.", Currency::Gold, 100, false},
        AvatarOptionSpec{"long", "hair", "Longo", "Cabelo comprido solto.", Currency::Gold, 100, false},
        AvatarOptionSpec{"ponytail", "hair", "Rabo de Cavalo", "Cabelo preso atrás.", Currency::Gold, 100, false},
        AvatarOptionSpec{"wavy", "hair", "Ondulado", "Cabelo ondulado com franja leve.", Currency::Gold, 100, false},
        AvatarOptionSpec{"twin_buns", "hair", "Coques Duplos", "Penteado estiloso com dois coques.", Currency::Gold, 100, false},
        // Eyes (pure eye & brow expressions — completely separate from Mouths & Accessories; all eye colors 0G!)
        AvatarOptionSpec{"classic", "eye", "Clássico", "Olhos expressivos estilo arte conceitual.", Currency::Gold, 0, true},
        AvatarOptionSpec{"wide", "eye", "Aberto", "Olhos grandes e brilhantes.", Currency::Gold, 100, false},
        AvatarOptionSpec{"determined", "eye", "Determinado", "Olhar focado de competidor.", Currency::Gold, 100, false},
        AvatarOptionSpec{"relaxed", "eye", "Relaxado", "Olhar tranquilo e descontraído.", Currency::Gold, 100, false},
        AvatarOptionSpec{"happy", "eye", "Alegre", "Olhos sorrindo com bochechas rosadas.", Currency::Gold, 100, false},
        AvatarOptionSpec{"sparkle", "eye", "Brilhantes", "Olhos grandes estilo anime com reflexo estelar vivo.", Currency::Gold, 100, false},
        AvatarOptionSpec{"wink", "eye", "Piscadela", "Um olho aberto expressivo e outro piscando alegremente.", Currency::Gold, 100, false},
        AvatarOptionSpec{"cool", "eye", "Confiante", "Olhar semi-cerrado afiado e estiloso.", Currency::Gold, 100, false},
        AvatarOptionSpec{"lashes", "eye", "Cílios Longos", "Olhar elegante com cílios laterais destacados.", Currency::Gold, 100, false},
        AvatarOptionSpec{"sleepy", "eye", "Sonolento", "Olhar calmo lo-fi de pálpebras baixas.", Currency::Gold, 100, false},
        AvatarOptionSpec{"girl", "eye", "Feminino", "Rosto feminino delicado com cílios curvados e bochechas rosadas.", Currency::Gold, 0, true},
        AvatarOptionSpec{"anime", "eye", "Estelar", "Olhos grandes estilo anime com brilho estelar.", Currency::Gold, 100, false},
        // Mouths (independent layer combinable with ANY eye style — all 10 mouths 100% free!)
        AvatarOptionSpec{"calm", "mouth", "Calma", "Expressão serena padrão.", Currency::Gold, 0, true},
        AvatarOptionSpec{"smile", "mouth", "Sorriso", "Sorriso leve e amigável.", Currency::Gold, 0, true},
        AvatarOptionSpec{"happy", "mouth", "Alegre", "Sorriso aberto animado.", Currency::Gold, 0, true},
        AvatarOptionSpec{"smirk", "mouth", "Confiante", "Meio sorriso estiloso.", Currency::Gold, 0, true},
        AvatarOptionSpec{"surprised", "mouth", "Surpreso", "Expressão curiosa em 'o'.", Currency::Gold, 0, true},
        AvatarOptionSpec{"grin", "mouth", "Sorriso Largo", "Sorriso radiante mostrando dentes brancos.", Currency::Gold, 0, true},
        AvatarOptionSpec{"cat", "mouth", "Gatinho", "Sorriso ':3' clássico e carismático.", Currency::Gold, 0, true},
        AvatarOptionSpec{"fang", "mouth", "Presinha", "Sorriso travesso com pequeno canino visível.", Currency::Gold, 0, true},
        AvatarOptionSpec{"pout", "mouth", "Biquinho", "Expressão emburrada e focada.", Currency::Gold, 0, true},
        AvatarOptionSpec{"whistle", "mouth", "Assobio", "Boquinha lateral descontraída.", Currency::Gold, 0, true},
        // Outfits (Hoodie is 100% free in ALL colors; all other outfits are purchased per color, or All-Colors HSL bundle at 50% off!)
        AvatarOptionSpec{"none", "outfit", "Regata", "Visual básico sem sobreposição.", Currency::Gold, 0, true},
        AvatarOptionSpec{"hoodie", "outfit", "Moletom", "Moletom grátis em todas as cores.", Currency::Gold, 0, true},
        AvatarOptionSpec{"tee", "outfit", "Camiseta", "Camiseta casual vendida por cor.", Currency::Gold, 200, false},
        AvatarOptionSpec{"jacket", "outfit", "Jaqueta", "Jaqueta urbana vendida por cor.", Currency::Gold, 200, false},
        AvatarOptionSpec{"dress", "outfit", "Vestido", "Vestido casual vendido por cor.", Currency::Gold, 200, false},
        AvatarOptionSpec{"cyber", "outfit", "Traje Cyber", "Uniforme futurista vendido por cor.", Currency::Gold, 500, false},
        AvatarOptionSpec{"kimono", "outfit", "Kimono", "Kimono tradicional vendido por cor.", Currency::Gold, 500, false},
        AvatarOptionSpec{"costume_santa", "outfit", "Papai Noel", "Fantasia completa de Papai Noel com gorro, vendida por cor.", Currency::Gold, 500, false},
        // Pants / Bottoms
        AvatarOptionSpec{"none", "pants", "Padrão", "Short básico da base.", Currency::Gold, 0, true},
        AvatarOptionSpec{"jeans", "pants", "Jeans", "Calça jeans casual.", Currency::Gold, 0, true},
        AvatarOptionSpec{"shorts", "pants", "Shorts", "Bermuda confortável.", Currency::Gold, 100, false},
        AvatarOptionSpec{"skirt", "pants", "Saia", "Saia estilosa.", Currency::Gold, 100, false},
        AvatarOptionSpec{"cargo", "pants", "Cargo", "Calça cargo urbana.", Currency::Gold, 100, false},
        // Shoes
        AvatarOptionSpec{"none", "shoe", "Descalço", "Sem calçado.", Currency::Gold, 0, true},
        AvatarOptionSpec{"sneakers", "shoe", "Tênis", "Tênis esportivo casual.", Currency::Gold, 100, false},
        AvatarOptionSpec{"highTops", "shoe", "Cano Alto", "Tênis retrô de cano alto.", Currency::Gold, 100, false},
        AvatarOptionSpec{"boots", "shoe", "Botas", "Botas robustas estilosas.", Currency::Gold, 100, false},
        // Accessories (100% independent layer — Glasses, Headset, Cap)
        AvatarOptionSpec{"none", "accessory", "Nenhum", "Sem acessório.", Currency::Gold, 0, true},
        AvatarOptionSpec{"glasses", "accessory", "Óculos", "Armação gamer estilosa.", Currency::Gold, 200, false},
        AvatarOptionSpec{"headset", "accessory", "Headset", "Headset gamer com LED.", Currency::Gold, 200, false},
        AvatarOptionSpec{"cap", "accessory", "Boné", "Boné casual estiloso.", Currency::Gold, 200, false},
        AvatarOptionSpec{"santa_beard", "accessory", "Barba Branca", "Barba branca de Papai Noel.", Currency::Gold, 200, false},
        AvatarOptionSpec{"bow", "accessory", "Laço", "Laço delicado de fita no cabelo.", Currency::Gold, 200, false},
        AvatarOptionSpec{"round_glasses", "accessory", "Óculos Redondo", "Armação redonda retrô estilosa.", Currency::Gold, 200, false},
        AvatarOptionSpec{"scarf", "accessory", "Cachecol", "Cachecol aconchegante de inverno.", Currency::Gold, 200, false}
    };
    return kOptions;
}

const AvatarOptionSpec* findAvatarOption(const std::string& category, const std::string& id) {
    for (const auto& opt : avatarOptionsCatalog()) {
        if (opt.category == category && opt.id == id) return &opt;
    }
    for (const auto& opt : g_dynamicAvatarOptions) {
        if (opt.category == category && opt.id == id) return &opt;
    }
    return nullptr;
}

const std::vector<TrophyShowcaseSlot>& defaultEarnedTrophiesPool() {
    static const std::vector<TrophyShowcaseSlot> kPool = {
        TrophyShowcaseSlot{
            "halo_spartan_legend", "Halo Infinite", "Spartan Legend", "platinum",
            ui::rgba(0x1e, 0x3a, 0x8a), ui::rgba(0x93, 0xc5, 0xfd)
        },
        TrophyShowcaseSlot{
            "forza_hall_of_fame", "Forza Horizon 5", "Hall of Fame", "gold",
            ui::rgba(0x92, 0x40, 0x0e), ui::rgba(0xfd, 0xe0, 0x47)
        },
        TrophyShowcaseSlot{
            "fortnite_victory_royale", "Fortnite", "Vitória Royale", "gold",
            ui::rgba(0x58, 0x1c, 0x87), ui::rgba(0xfb, 0xbf, 0x24)
        },
        TrophyShowcaseSlot{
            "hifi_rush_rockstar", "Hi-Fi RUSH", "Rockstar Perfect", "silver",
            ui::rgba(0x0f, 0x76, 0x6e), ui::rgba(0xe2, 0xe8, 0xf0)
        },
        TrophyShowcaseSlot{
            "sot_pirate_legend", "Sea of Thieves", "Lenda dos Mares", "silver",
            ui::rgba(0x14, 0x53, 0x2d), ui::rgba(0x86, 0xef, 0xac)
        },
        TrophyShowcaseSlot{
            "minecraft_free_the_end", "Minecraft", "Free the End", "bronze",
            ui::rgba(0x7c, 0x2d, 0x12), ui::rgba(0xfb, 0x92, 0x3c)
        }
    };
    return kPool;
}

LoftMap::LoftMap() {
    resetDefault();
}

void LoftMap::resetUnlocksToDefault() {
    unlockedKeys_.clear();

    for (const auto& opt : floorPatternsCatalog()) {
        if (opt.defaultUnlocked) unlockedKeys_.insert(makeOptionKey(opt.kind, opt.id));
    }
    for (const auto& opt : wallPatternsCatalog()) {
        if (opt.defaultUnlocked) unlockedKeys_.insert(makeOptionKey(opt.kind, opt.id));
    }
    for (const auto& opt : windowDecorsCatalog()) {
        if (opt.defaultUnlocked) unlockedKeys_.insert(makeOptionKey(opt.kind, opt.id));
    }
    for (const auto& opt : avatarOptionsCatalog()) {
        if (opt.defaultUnlocked) unlockedKeys_.insert(makeOptionKey(opt.category, opt.id));
    }
}

void LoftMap::resetDefault() {
    width_ = kMapWidth;
    height_ = kMapHeight;
    tileWidth_ = kTileSize;
    tileHeight_ = kTileSize;
    nextUidCounter_ = 100;
    hasCustomColliderGrid_ = false;
    rackConsoleSlotsAllowed_ = true;

    wallet_ = LoftWallet{};
    roomStyle_ = RoomStyle{};
    avatarConfig_ = AvatarConfig{};
    kartStyle_ = KartStyle{};
    tcgProfile_ = tcg::TcgProfile{};
    placedItems_.clear();
    inventory_.clear();
    resetUnlocksToDefault();

    const auto& pool = defaultEarnedTrophiesPool();
    for (size_t i = 0; i < trophyShowcase_.size(); ++i) {
        trophyShowcase_[i] = i < pool.size() ? pool[i] : TrophyShowcaseSlot{};
    }

    // New offline rooms start with the Kart cartridge and a Series S in the rack.
    placedItems_.push_back(PlacedItem{"window_rain", "window_rain", 4, 1, 0, false, "", -1});
    placedItems_.push_back(PlacedItem{"tv_wall", "tv_wall", 10, 1, 0, false, "", 1});
    placedItems_.push_back(PlacedItem{"tv_rack", "tv_rack", 10, 2, 0, false, "", -1});
    placedItems_.push_back(PlacedItem{"console_xbox_series_s", "console_xbox_series_s",
                                      11, 2, 0, true, "tv_rack", -1});
    placedItems_.back().inRackConsoleSlot = true;
    addInventory(kKartCartridgeId);
    placedItems_.push_back(PlacedItem{"rug_blue", "rug_blue", 8, 3, 0, false, "", -1});
    placedItems_.push_back(PlacedItem{"counter", "counter", 10, 4, 0, false, "", -1});
    placedItems_.push_back(PlacedItem{"food_bread", "food_bread", 11, 4, 0, true, "counter", 4});
    placedItems_.push_back(PlacedItem{"sofa", "sofa", 10, 6, 0, false, "", -1});
    placedItems_.push_back(PlacedItem{"table_wood", "table_wood", 19, 5, 0, false, "", -1});
    placedItems_.push_back(PlacedItem{"game_tcg", "game_tcg", 20, 5, 0, true, "table_wood", -1});
    placedItems_.push_back(PlacedItem{"chair_cafe", "chair_cafe", 20, 4, 2, false, "", -1});
    placedItems_.push_back(PlacedItem{"lamp", "lamp", 1, 2, 0, false, "", -1});
    placedItems_.push_back(PlacedItem{"lamp_2", "lamp", 23, 11, 0, false, "", -1});

    rebuildColliders();
}

bool LoftMap::isTileWalkable(int tx, int ty) const {
    if (tx < 0 || tx >= width_ || ty < 0 || ty >= height_) return false;
    const size_t idx = static_cast<size_t>(ty) * static_cast<size_t>(width_) + static_cast<size_t>(tx);
    if (idx >= colliders_.size()) return false;
    return colliders_[idx] == 0;
}

bool LoftMap::isWorldFootWalkable(float worldX, float worldY) const {
    if (tileWidth_ <= 0 || tileHeight_ <= 0) return false;

    if (hasCustomColliderGrid_) {
        const float minX = worldX - 10.0f;
        const float maxX = worldX + 10.0f - 0.001f;
        const float minY = worldY - 6.0f;
        const float maxY = worldY + 6.0f - 0.001f;

        const int minTx = static_cast<int>(std::floor(minX / static_cast<float>(tileWidth_)));
        const int maxTx = static_cast<int>(std::floor(maxX / static_cast<float>(tileWidth_)));
        const int minTy = static_cast<int>(std::floor(minY / static_cast<float>(tileHeight_)));
        const int maxTy = static_cast<int>(std::floor(maxY / static_cast<float>(tileHeight_)));

        for (int ty = minTy; ty <= maxTy; ++ty) {
            for (int tx = minTx; tx <= maxTx; ++tx) {
                if (!isTileWalkable(tx, ty)) return false;
            }
        }
        return true;
    }

    // 27x11 world-px body/foot hitbox (keeps 1-tile 32px corridors walkable while preventing side body clipping!)
    constexpr float kFootHalfW = 13.5f;
    constexpr float kFootHalfH = 5.5f;
    constexpr float kWallHalfW = 18.5f;
    const float tw = static_cast<float>(tileWidth_);
    const float th = static_cast<float>(tileHeight_);

    // 1. Exact interior architectural wall boundaries (full chibi shoulder/head clearance on side walls)
    if (worldX - kWallHalfW < 1.0f * tw) return false;
    if (worldX + kWallHalfW > static_cast<float>(width_ - 1) * tw) return false;
    if (worldY - kFootHalfH < 2.66f * th) return false;

    const bool inDoorwayX = (width_ >= 15) &&
                            ((worldX - kFootHalfW) >= 11.15f * tw) &&
                            ((worldX + kFootHalfW) <= 13.85f * tw);
    const float maxFloorY = (static_cast<float>(height_ - 1) + (inDoorwayX ? 0.22f : 0.0f)) * th;
    if (worldY + kFootHalfH > maxFloorY) return false;

    // 2. Exact world-space visual base colliders of placed solid furniture
    const float avMinX = worldX - kFootHalfW;
    const float avMaxX = worldX + kFootHalfW;
    const float avMinY = worldY - kFootHalfH;
    const float avMaxY = worldY + kFootHalfH;

    for (const auto& item : placedItems_) {
        if (item.onSurface) continue;
        const WorldColliderShape col = computeItemWorldCollider(item, *this);
        if (!col.active) continue;
        if (col.isEllipse) {
            const float rx = std::max(1.0f, col.c + kFootHalfW);
            const float ry = std::max(1.0f, col.d + kFootHalfH);
            const float dx = (worldX - col.a) / rx;
            const float dy = (worldY - col.b) / ry;
            if (dx * dx + dy * dy < 1.0f) return false;
        } else {
            if (avMaxX > col.a && avMinX < col.c && avMaxY > col.b && avMinY < col.d) {
                return false;
            }
        }
    }

    return true;
}

void LoftMap::rebuildColliders() {
    if (width_ <= 0 || height_ <= 0) {
        colliders_.clear();
        return;
    }

    colliders_.assign(static_cast<size_t>(width_) * static_cast<size_t>(height_), 0);

    // Outer walls and 2-tile back wall (tx == 0, tx == width_-1, ty < 3, ty == height_-1)
    for (int ty = 0; ty < height_; ++ty) {
        for (int tx = 0; tx < width_; ++tx) {
            if (tx == 0 || tx == width_ - 1 || ty < 3 || ty >= height_ - 1) {
                colliders_[static_cast<size_t>(ty) * static_cast<size_t>(width_) + static_cast<size_t>(tx)] = 1;
            }
        }
    }

    for (const auto& item : placedItems_) {
        if (item.onSurface) continue;
        const FurnitureSpec* spec = findFurnitureSpec(item.catalogId);
        if (!spec || !spec->collides) continue;

        auto [iw, ih] = rotatedItemDims(item.catalogId, item.rot);
        const bool walkableTopRow = isSofaId(item.catalogId) && (item.rot % 2 == 1) && ih >= 5;
        const int startDy = walkableTopRow ? 1 : 0;
        for (int dy = startDy; dy < ih; ++dy) {
            for (int dx = 0; dx < iw; ++dx) {
                const int cx = item.tx + dx;
                const int cy = item.ty + dy;
                if (cx >= 0 && cx < width_ && cy >= 0 && cy < height_) {
                    colliders_[static_cast<size_t>(cy) * static_cast<size_t>(width_) + static_cast<size_t>(cx)] = 1;
                }
            }
        }
    }
}

bool LoftMap::overlapsSouthEntrance(int tx, int ty, int w, int h) const {
    const int center = width_ / 2;
    return tx <= center + 1 && tx + w > center - 1 && ty + h > height_ - 2;
}

bool LoftMap::clearSouthEntrance() {
    std::vector<std::string> obstructing;
    for (const auto& item : placedItems_) {
        const auto [w, h] = rotatedItemDims(item.catalogId, item.rot);
        if (!item.onSurface && !isRugId(item.catalogId) && overlapsSouthEntrance(item.tx, item.ty, w, h))
            obstructing.push_back(item.uid);
    }
    for (const auto& uid : obstructing) removePlacedToInventory(uid);
    return !obstructing.empty();
}

PlacementResult LoftMap::canPlaceItem(const std::string& catalogId, int tx, int ty, int rot,
                                      float avatarWorldX, float avatarWorldY) const {
    const FurnitureSpec* spec = findFurnitureSpec(catalogId);
    if (!spec) return {};

    auto [iw, ih] = rotatedItemDims(catalogId, rot);
    if (iw <= 0 || ih <= 0) return {};
    if (spec->placement != PlacementType::Rug && overlapsSouthEntrance(tx, ty, iw, ih)) return {};

    // Horizontal interior room bounds
    if (tx < 1 || tx + iw > width_ - 1) return {};

    // 1. Window / Wall-mounted decor (tv_wall, window_*, neon_sign)
    if (spec->placement == PlacementType::Window) {
        if (ty != 1 || ty + ih > height_ - 1) return {};
        for (const auto& existing : placedItems_) {
            if (existing.onSurface) continue;
            const FurnitureSpec* es = findFurnitureSpec(existing.catalogId);
            if (!es) continue;
            if (es->placement != PlacementType::Window) continue;
            auto [ew, eh] = rotatedItemDims(existing.catalogId, existing.rot);
            if (rectsOverlap(tx, ty, iw, ih, existing.tx, existing.ty, ew, eh)) {
                return {};
            }
        }
        return {true, false, ""};
    }

    // 2. Rug (carpet layer below furniture & avatars — rugs may freely layer on top of other rugs!)
    if (spec->placement == PlacementType::Rug) {
        if (ty < 3 || ty + ih > height_ - 1) return {};
        return {true, false, ""};
    }

    // 3a. Modular 3x3 Card Game (game_uno, game_poker, game_tcg): MUST be placed on an empty 3x3 round table
    if (isCardGameId(catalogId)) {
        for (const auto& surf : placedItems_) {
            if (surf.onSurface || !isRoundTableId(surf.catalogId)) continue;
            auto [sw, sh] = rotatedItemDims(surf.catalogId, surf.rot);
            // Accept if cursor (tx, ty) or 3x3 footprint overlaps the round table (auto-snaps to surf.tx, surf.ty)
            if (!rectsOverlap(tx, ty, iw, ih, surf.tx, surf.ty, sw, sh)) continue;
            // Round table must have ZERO other items on top of it (mutually exclusive with 1x1 centerpieces & other games)
            bool hasItemOnTable = false;
            for (const auto& other : placedItems_) {
                if (other.onSurface && other.parentUid == surf.uid) {
                    hasItemOnTable = true;
                    break;
                }
            }
            if (!hasItemOnTable) {
                return {true, true, surf.uid};
            }
            return {};
        }
        return {};
    }

    // 3b. Tabletop item (strictly 1x1 only) placed on top of an isSurface item
    if (spec->tabletop && iw == 1 && ih == 1) {
        for (const auto& surf : placedItems_) {
            if (surf.onSurface) continue;
            const FurnitureSpec* ss = findFurnitureSpec(surf.catalogId);
            if (!ss || !ss->isSurface) continue;

            auto [sw, sh] = rotatedItemDims(surf.catalogId, surf.rot);
            if (!rectContains(surf.tx, surf.ty, sw, sh, tx, ty, iw, ih)) continue;

            if (rackConsoleSlotsAllowed_ && surf.catalogId == "tv_rack" && isConsolePropId(catalogId)) {
                if (findRackConsole(surf.uid)) return {};
                return {true, true, surf.uid, true};
            }
            if (catalogId == kKartCartridgeId &&
                !isRoundTableId(surf.catalogId) && surf.catalogId != "counter") {
                return {};
            }

            // Limit tv_rack to 3 slots, counter to 2 centered slots, fridge/fridge_slim & 3x3 round tables to 1 slot
            if (surf.catalogId == "tv_rack" || surf.catalogId == "counter" ||
                isFridgeId(surf.catalogId) || isRoundTableId(surf.catalogId)) {
                const int maxSlots = (surf.catalogId == "tv_rack") ? 3
                                   : ((surf.catalogId == "counter") ? 2 : 1);
                int onSurfCount = 0;
                for (const auto& other : placedItems_) {
                    if (other.onSurface && !other.inRackConsoleSlot && other.parentUid == surf.uid) {
                        ++onSurfCount;
                    }
                }
                if (onSurfCount >= maxSlots) return {};
            }

            // Compute effective snapped tile for counter (2 centered slots: left=(tx+1,ty), right=(tx+2,ty))
            int effTx = tx;
            int effTy = ty;
            if (surf.catalogId == "counter") {
                effTx = (tx < surf.tx + 2) ? (surf.tx + 1) : (surf.tx + 2);
                effTy = surf.ty;
            }

            // Ensure no other tabletop item already occupies these tiles on the surface
            bool blockedOnSurface = false;
            for (const auto& other : placedItems_) {
                if (!other.onSurface || other.inRackConsoleSlot) continue;
                auto [ow, oh] = rotatedItemDims(other.catalogId, other.rot);
                if (rectsOverlap(effTx, effTy, iw, ih, other.tx, other.ty, ow, oh)) {
                    blockedOnSurface = true;
                    break;
                }
            }
            if (!blockedOnSurface) {
                return {true, true, surf.uid};
            }
            return {};
        }
    }

    if (catalogId == kKartCartridgeId) return {};

    // 4. Tall (ty >= 2), Lamps (ty >= 2 near baseboard) and Floor (ty >= 3) placement on the room grid
    // Floor items may tuck one row behind the front cutaway wall.
    const int minTy = (spec->placement == PlacementType::Tall || isLampId(catalogId)) ? 2 : 3;
    const int maxEndY = (spec->placement == PlacementType::Floor) ? height_ : (height_ - 1);
    if (ty < minTy || ty + ih > maxEndY) return {};

    for (const auto& existing : placedItems_) {
        if (existing.onSurface) continue;
        const FurnitureSpec* es = findFurnitureSpec(existing.catalogId);
        if (!es || es->placement == PlacementType::Rug || es->placement == PlacementType::Window) continue;
        auto [ew, eh] = rotatedItemDims(existing.catalogId, existing.rot);
        if (rectsOverlap(tx, ty, iw, ih, existing.tx, existing.ty, ew, eh)) {
            return {};
        }
    }

    // Prevent trapping the avatar inside solid furniture (using exact world-space visual base shape)
    if (spec->collides && avatarWorldX > -500.0f && avatarWorldY > -500.0f) {
        PlacedItem cand{};
        cand.catalogId = catalogId;
        cand.tx = tx;
        cand.ty = ty;
        cand.rot = rot;
        const WorldColliderShape col = computeItemWorldCollider(cand, *this);
        if (col.active) {
            constexpr float kFootHalfW = 13.5f;
            constexpr float kFootHalfH = 5.5f;
            if (col.isEllipse) {
                const float rx = std::max(1.0f, col.c + kFootHalfW);
                const float ry = std::max(1.0f, col.d + kFootHalfH);
                const float dx = (avatarWorldX - col.a) / rx;
                const float dy = (avatarWorldY - col.b) / ry;
                if (dx * dx + dy * dy < 1.0f) return {};
            } else {
                if ((avatarWorldX + kFootHalfW) > col.a && (avatarWorldX - kFootHalfW) < col.c &&
                    (avatarWorldY + kFootHalfH) > col.b && (avatarWorldY - kFootHalfH) < col.d) {
                    return {};
                }
            }
        }
    }

    return {true, false, ""};
}

bool LoftMap::placeFromInventory(const std::string& inventoryKey, int tx, int ty, int rot,
                                 float avatarWorldX, float avatarWorldY) {
    if (inventoryCount(inventoryKey) <= 0) return false;

    std::string catalogId;
    ui::Color primaryColor = 0;
    ui::Color secondaryColor = 0;
    int decodedUsesLeft = -1;
    if (!decodeFurnitureVariantKey(inventoryKey, catalogId, primaryColor, secondaryColor, &decodedUsesLeft)) {
        return false;
    }

    const PlacementResult res = canPlaceItem(catalogId, tx, ty, rot, avatarWorldX, avatarWorldY);
    if (!res.ok) return false;

    const FurnitureSpec* spec = findFurnitureSpec(catalogId);
    if (!spec) return false;

    std::string uid;
    do {
        uid = "item_" + std::to_string(nextUidCounter_++);
    } while (findPlacedByUid(uid) != nullptr);

    addInventory(inventoryKey, -1);

    PlacedItem item;
    item.uid = std::move(uid);
    item.catalogId = catalogId;
    item.tx = tx;
    item.ty = ty;
    const int rotStates = itemRotationStates(catalogId);
    item.rot = spec->rotatable ? (((rot % rotStates) + rotStates) % rotStates) : 0;
    item.onSurface = res.onSurface;
    item.parentUid = res.parentUid;
    item.inRackConsoleSlot = res.inRackConsoleSlot;
    if (item.onSurface && !item.parentUid.empty()) {
        if (const PlacedItem* parent = findPlacedByUid(item.parentUid)) {
            if (item.inRackConsoleSlot) {
                item.tx = parent->tx + 1;
                item.ty = parent->ty;
            } else if (isRoundTableId(parent->catalogId)) {
                if (isCardGameId(catalogId)) {
                    item.tx = parent->tx;
                    item.ty = parent->ty;
                } else {
                    // Snap 1x1 decoration cleanly to center of 3x3 round table
                    item.tx = parent->tx + 1;
                    item.ty = parent->ty + 1;
                }
            } else if (parent->catalogId == "counter") {
                // Snap cleanly to one of the 2 equally-spaced middle slots on the counter
                item.tx = (tx < parent->tx + 2) ? (parent->tx + 1) : (parent->tx + 2);
                item.ty = parent->ty;
            }
        }
    }
    if (spec->consumable.enabled) {
        item.usesLeft = (decodedUsesLeft >= 0)
                            ? std::min(decodedUsesLeft, spec->consumable.maxUses)
                            : spec->consumable.maxUses;
    } else {
        item.usesLeft = isWallTvId(catalogId) ? 0 : -1;
    }
    item.primaryColor = primaryColor;
    item.secondaryColor = secondaryColor;

    placedItems_.push_back(std::move(item));
    rebuildColliders();
    return true;
}

bool LoftMap::placeGuestConsumable(const std::string& catalogId, int tx, int ty, int rot,
                                   ui::Color primaryColor, ui::Color secondaryColor, int usesLeft,
                                   float avatarWorldX, float avatarWorldY) {
    const FurnitureSpec* spec = findFurnitureSpec(catalogId);
    if (!spec || !spec->consumable.enabled) return false;
    const PlacementResult res = canPlaceItem(catalogId, tx, ty, rot, avatarWorldX, avatarWorldY);
    if (!res.ok) return false;

    std::string uid;
    do {
        uid = "item_" + std::to_string(nextUidCounter_++);
    } while (findPlacedByUid(uid) != nullptr);

    PlacedItem item;
    item.uid = std::move(uid);
    item.catalogId = catalogId;
    item.tx = tx;
    item.ty = ty;
    const int rotStates = itemRotationStates(catalogId);
    item.rot = spec->rotatable ? (((rot % rotStates) + rotStates) % rotStates) : 0;
    item.onSurface = res.onSurface;
    item.parentUid = res.parentUid;
    item.inRackConsoleSlot = res.inRackConsoleSlot;
    if (item.onSurface && !item.parentUid.empty()) {
        if (const PlacedItem* parent = findPlacedByUid(item.parentUid)) {
            if (isRoundTableId(parent->catalogId)) {
                item.tx = parent->tx + 1;
                item.ty = parent->ty + 1;
            } else if (parent->catalogId == "counter") {
                item.tx = (tx < parent->tx + 2) ? (parent->tx + 1) : (parent->tx + 2);
                item.ty = parent->ty;
            }
        }
    }
    item.usesLeft = (usesLeft >= 0) ? std::min(usesLeft, spec->consumable.maxUses) : spec->consumable.maxUses;
    item.primaryColor = primaryColor;
    item.secondaryColor = secondaryColor;
    placedItems_.push_back(std::move(item));
    rebuildColliders();
    return true;
}

bool LoftMap::removePlacedToInventory(const std::string& uid) {
    auto targetIt = std::find_if(placedItems_.begin(), placedItems_.end(),
                                 [&](const PlacedItem& item) { return item.uid == uid; });
    if (targetIt == placedItems_.end()) return false;

    std::vector<std::string> returnedInventoryKeys;
    returnedInventoryKeys.push_back(
        encodeFurnitureVariantKey(targetIt->catalogId, targetIt->primaryColor,
                                  targetIt->secondaryColor, targetIt->usesLeft));

    for (const auto& item : placedItems_) {
        if (item.onSurface && item.parentUid == uid) {
            returnedInventoryKeys.push_back(
                encodeFurnitureVariantKey(item.catalogId, item.primaryColor,
                                          item.secondaryColor, item.usesLeft));
        }
    }

    placedItems_.erase(
        std::remove_if(placedItems_.begin(), placedItems_.end(),
                       [&](const PlacedItem& item) {
                           return item.uid == uid || (item.onSurface && item.parentUid == uid);
                       }),
        placedItems_.end());

    for (const auto& invKey : returnedInventoryKeys) {
        addInventory(invKey, 1);
    }

    rebuildColliders();
    return true;
}

const PlacedItem* LoftMap::findNearbyItem(float probeWorldX, float probeWorldY, bool onlyInteractive) const {
    const float tileSpan = static_cast<float>(std::max(tileWidth_, tileHeight_));
    const float baseMaxRadius = tileSpan * 0.65f;

    const PlacedItem* best = nullptr;
    float bestDist = std::numeric_limits<float>::max();
    int bestTier = -1;
    bool bestInteractive = false;

    for (const auto& item : placedItems_) {
        const FurnitureSpec* spec = findFurnitureSpec(item.catalogId);
        if (!spec) continue;

        bool interactive = spec->interactive || (item.inRackConsoleSlot && isConsolePropId(item.catalogId));
        if (isWindowId(item.catalogId)) {
            interactive = (roomStyle_.windowDecor == "curtains" || roomStyle_.windowDecor == "blinds");
        }
        if (onlyInteractive && !interactive) continue;

        auto [iw, ih] = rotatedItemDims(item.catalogId, item.rot);
        float x0 = static_cast<float>(item.tx * tileWidth_);
        float y0 = static_cast<float>(item.ty * tileHeight_);
        float x1 = static_cast<float>((item.tx + iw) * tileWidth_);
        float y1 = static_cast<float>((item.ty + ih) * tileHeight_);

        // Account for visual stool/chair tucking so picking up or sitting matches visual position!
        if (!item.onSurface && isSingleSeatId(item.catalogId)) {
            const StoolTuckTiles tuck = computeStoolTuckTiles(item, *this);
            x0 += tuck.dx * static_cast<float>(tileWidth_);
            x1 += tuck.dx * static_cast<float>(tileWidth_);
            y0 += tuck.dy * static_cast<float>(tileHeight_);
            y1 += tuck.dy * static_cast<float>(tileHeight_);
        }

        const float dx = std::max({x0 - probeWorldX, 0.0f, probeWorldX - x1});
        const float dy = std::max({y0 - probeWorldY, 0.0f, probeWorldY - y1});
        float dist = std::hypot(dx, dy);
        float maxRadius = baseMaxRadius;

        if (spec->placement == PlacementType::Window) {
            maxRadius = tileSpan * 0.95f;
        }

        // Tabletop games & 1x1 items placed on a 3x2 round table are reachable from ALL 4 sides of the parent table!
        if (item.onSurface && !item.parentUid.empty()) {
            if (const PlacedItem* parent = findPlacedByUid(item.parentUid)) {
                if (isRoundTableId(parent->catalogId)) {
                    const auto [pw, ph] = rotatedItemDims(parent->catalogId, parent->rot);
                    const float px0 = static_cast<float>(parent->tx * tileWidth_);
                    const float py0 = static_cast<float>(parent->ty * tileHeight_);
                    const float px1 = static_cast<float>((parent->tx + pw) * tileWidth_);
                    const float py1 = static_cast<float>((parent->ty + ph) * tileHeight_);
                    const float pdx = std::max({px0 - probeWorldX, 0.0f, probeWorldX - px1});
                    const float pdy = std::max({py0 - probeWorldY, 0.0f, probeWorldY - py1});
                    dist = std::min(dist, std::hypot(pdx, pdy));
                    maxRadius = std::max(maxRadius, tileSpan * 0.85f);
                }
            }
        }

        if (dist > maxRadius) continue;

        const int tier = itemPriorityTier(item, spec);

        if (!best) {
            best = &item;
            bestDist = dist;
            bestTier = tier;
            bestInteractive = interactive;
            continue;
        }

        // Non-rugs always beat rugs underneath furniture; tabletop items beat their parent surface;
        // stacked rugs (tier == 0) prefer the topmost (latest in placedItems_) rug!
        bool takeNew = false;
        const auto pointsAtGameSeat = [&](const PlacedItem& target, float distance) {
            return onlyInteractive && distance <= tileSpan * 0.25f && !gameAtSeat(target).empty();
        };
        const bool seatFocused = pointsAtGameSeat(item, dist);
        if (seatFocused != pointsAtGameSeat(*best, bestDist)) {
            takeNew = seatFocused;
        } else if ((tier == 0) != (bestTier == 0)) {
            takeNew = (tier > bestTier);
        } else if (tier == 0 && bestTier == 0 && std::fabs(dist - bestDist) <= 2.0f) {
            takeNew = true;
        } else if (item.onSurface && item.parentUid == best->uid) {
            takeNew = true;
        } else if (best->onSurface && best->parentUid == item.uid) {
            takeNew = false;
        } else if (std::fabs(dist - bestDist) > 2.0f) {
            takeNew = (dist < bestDist);
        } else if (tier != bestTier) {
            takeNew = (tier > bestTier);
        } else if (interactive != bestInteractive) {
            takeNew = interactive;
        } else {
            takeNew = (dist < bestDist);
        }

        if (takeNew) {
            best = &item;
            bestDist = dist;
            bestTier = tier;
            bestInteractive = interactive;
        }
    }

    return best;
}

PlacedItem* LoftMap::findPlacedByUid(const std::string& uid) {
    for (auto& item : placedItems_) {
        if (item.uid == uid) return &item;
    }
    return nullptr;
}

const PlacedItem* LoftMap::findPlacedByUid(const std::string& uid) const {
    for (const auto& item : placedItems_) {
        if (item.uid == uid) return &item;
    }
    return nullptr;
}

const PlacedItem* LoftMap::findRackConsole(const std::string& rackUid) const {
    const PlacedItem* rack = findPlacedByUid(rackUid);
    if (!rack || rack->onSurface || rack->catalogId != "tv_rack") return nullptr;
    for (const auto& item : placedItems_) {
        if (item.onSurface && item.parentUid == rackUid && item.inRackConsoleSlot &&
            isConsolePropId(item.catalogId)) {
            return &item;
        }
    }
    return nullptr;
}

const PlacedItem* LoftMap::findCardGameOnTable(const std::string& tableUid) const {
    if (tableUid.empty()) return nullptr;
    for (const auto& item : placedItems_) {
        if (item.onSurface && item.parentUid == tableUid && isCardGameId(item.catalogId)) {
            return &item;
        }
    }
    return nullptr;
}

LoftMap::AdjacentTableSide LoftMap::findAdjacentRoundTableSide(float worldX, float worldY) const {
    const float txF = worldX / static_cast<float>(kTileSize);
    const float tyF = worldY / static_cast<float>(kTileSize);
    AdjacentTableSide best;
    float bestDist = 1e9f;

    for (const auto& tbl : placedItems_) {
        if (tbl.onSurface || !isRoundTableId(tbl.catalogId)) continue;
        const auto [tw, th] = rotatedItemDims(tbl.catalogId, tbl.rot);
        const float cx = static_cast<float>(tbl.tx) + static_cast<float>(tw) * 0.5f;
        const float cy = static_cast<float>(tbl.ty) + static_cast<float>(th) * 0.5f;
        const float dx = txF - cx;
        const float dy = tyF - cy;
        // Must be within 1.5 tiles around the 3x2 table perimeter
        if (std::abs(dx) > 2.85f || std::abs(dy) > 2.45f) continue;
        const float dist = std::hypot(dx, dy);
        if (dist >= bestDist) continue;
        bestDist = dist;

        best.tableUid = tbl.uid;
        if (const PlacedItem* game = findCardGameOnTable(tbl.uid)) {
            best.gameUid = game->uid;
            best.gameCatalogId = game->catalogId;
        } else {
            best.gameUid.clear();
            best.gameCatalogId.clear();
        }
        if (std::abs(dy) >= std::abs(dx)) {
            if (dy < 0.0f) {
                best.sideBit = kTableSideNorth;
                best.faceTable = Facing::Down;
            } else {
                best.sideBit = kTableSideSouth;
                best.faceTable = Facing::Up;
            }
        } else {
            if (dx < 0.0f) {
                best.sideBit = kTableSideWest;
                best.faceTable = Facing::Right;
            } else {
                best.sideBit = kTableSideEast;
                best.faceTable = Facing::Left;
            }
        }
    }
    return best;
}

bool LoftMap::isOptionUnlocked(const std::string& kindOrCategory, const std::string& id) const {
    if (unlockedKeys_.count(makeOptionKey(kindOrCategory, id)) > 0) return true;
    if (kindOrCategory == "outfit") {
        // Legacy purchases granted the piece with the first swatch or bundle.
        const auto prefix = "outfit_color:" + id + ":";
        const auto first = unlockedKeys_.lower_bound(prefix);
        if ((first != unlockedKeys_.end() && first->starts_with(prefix)) ||
            unlockedKeys_.count("outfit_all:" + id)) return true;
    }
    if (const auto* surf = findSurfaceOption(kindOrCategory, id)) {
        if (surf->defaultUnlocked) return true;
    }
    if (const auto* av = findAvatarOption(kindOrCategory, id)) {
        if (av->defaultUnlocked) return true;
    }
    return false;
}

void LoftMap::unlockOption(const std::string& kindOrCategory, const std::string& id) {
    unlockedKeys_.insert(makeOptionKey(kindOrCategory, id));
}

bool LoftMap::isStandardOutfitPresetColor(ui::Color color, std::string* outName) {
    const uint32_t rgb = color & 0x00FFFFFFu;
    for (const auto& sw : outfitPresetPalette()) {
        if ((sw.color & 0x00FFFFFFu) == rgb) {
            if (outName) *outName = sw.name;
            return true;
        }
    }
    return false;
}

bool LoftMap::isOutfitAllColorsUnlocked(const std::string& outfitId) const {
    if (outfitId.empty() || outfitId == "none" || outfitId == "hoodie") return true;
    return isOptionUnlocked("outfit_all", outfitId);
}

bool LoftMap::isOutfitColorUnlocked(const std::string& outfitId, ui::Color color) const {
    if (isOutfitAllColorsUnlocked(outfitId)) return true;
    const auto hex = formatRgbHexKey(color);
    if (isFullCostumeOutfit(outfitId)) {
        return isOptionUnlocked("outfit_color", outfitId + ":" + hex);
    }
    return hex == "#283246" || isOptionUnlocked("outfit_color", outfitId + ":" + hex);
}

int LoftMap::countOwnedOutfitPresetColors(const std::string& outfitId) const {
    if (isOutfitAllColorsUnlocked(outfitId)) return 16;
    int count = 0;
    for (const auto& sw : outfitPresetPalette()) {
        if (isOutfitColorUnlocked(outfitId, sw.color)) {
            ++count;
        }
    }
    return count;
}

int LoftMap::outfitAllColorsBundlePrice(const std::string& outfitId) const {
    if (outfitId.empty() || outfitId == "none" || outfitId == "hoodie") return 0;
    if (isFullCostumeOutfit(outfitId)) return 2000;
    const AvatarOptionSpec* spec = findAvatarOption("outfit", outfitId);
    if (!spec || spec->price <= 0) return 0;
    return 1000;
}

void LoftMap::unlockOutfitColor(const std::string& outfitId, ui::Color color) {
    if (outfitId.empty() || outfitId == "none" || outfitId == "hoodie") return;
    unlockOption("outfit_color", outfitId + ":" + formatRgbHexKey(color));
}

void LoftMap::unlockOutfitAllColors(const std::string& outfitId) {
    if (outfitId.empty() || outfitId == "none" || outfitId == "hoodie") return;
    unlockOption("outfit_all", outfitId);
}

int LoftMap::awardMinigameGold(int amount, const std::string& description,
                               int64_t nowEpochOverride, std::string_view utcDateOverride) {
    if (amount <= 0) return 0;
    const int64_t nowEpoch = nowEpochOverride >= 0
        ? nowEpochOverride
        : static_cast<int64_t>(std::time(nullptr));
    std::string today;
    if (!utcDateOverride.empty()) {
        today = std::string(utcDateOverride);
    } else if (nowEpochOverride >= 0) {
        std::time_t ts = static_cast<std::time_t>(nowEpoch);
        std::tm utc{};
#if defined(_WIN32)
        gmtime_s(&utc, &ts);
#else
        gmtime_r(&ts, &utc);
#endif
        char buf[16];
        today = (std::strftime(buf, sizeof(buf), "%Y-%m-%d", &utc) != 0) ? buf : "1970-01-01";
    } else {
        today = todayDateString();
    }

    if (wallet_.minigameGoldUtcDate != today) {
        wallet_.minigameGoldUtcDate = today;
        wallet_.minigameGoldEarnedToday = 0;
    }

    const int64_t cutoff = nowEpoch - 3600;
    wallet_.minigameHourlyAwards.erase(
        std::remove_if(wallet_.minigameHourlyAwards.begin(), wallet_.minigameHourlyAwards.end(),
                       [cutoff](const std::pair<int64_t, int>& entry) {
                           return entry.first < cutoff || entry.second <= 0;
                       }),
        wallet_.minigameHourlyAwards.end());

    int earnedHour = 0;
    for (const auto& entry : wallet_.minigameHourlyAwards) {
        earnedHour += entry.second;
    }

    const int remainingHour = std::max(0, kMinigameHourlyGoldCap - earnedHour);
    const int remainingDay = std::max(0, kMinigameDailyGoldCap - wallet_.minigameGoldEarnedToday);
    const int credited = std::min({amount, remainingHour, remainingDay});
    if (credited <= 0) return 0;

    wallet_.minigameGoldEarnedToday += credited;
    wallet_.minigameHourlyAwards.emplace_back(nowEpoch, credited);

    const int64_t nextGold = static_cast<int64_t>(wallet_.gold) + static_cast<int64_t>(credited);
    wallet_.gold = static_cast<int>(std::min<int64_t>(nextGold, std::numeric_limits<int>::max()));

    TransactionRecord tx;
    tx.date = today;
    tx.description = description.empty() ? "Vitoria em minigame: Minigame" : description;
    tx.delta = credited;
    tx.currency = Currency::Gold;
    wallet_.transactions.push_back(std::move(tx));
    constexpr size_t kMaxTransactions = 100;
    if (wallet_.transactions.size() > kMaxTransactions) {
        wallet_.transactions.erase(
            wallet_.transactions.begin(),
            wallet_.transactions.begin() + static_cast<std::ptrdiff_t>(wallet_.transactions.size() - kMaxTransactions));
    }
    return credited;
}

bool LoftMap::awardMinigameWinGold(int amount, const std::string& gameName) {
    if (amount <= 0) return false;
    const std::string desc = "Vitoria em minigame: " + (gameName.empty() ? std::string("Minigame") : gameName);
    return awardMinigameGold(amount, desc) > 0;
}

bool LoftMap::applyGoldDelta(int delta, const std::string& description) {
    if (delta == 0) return true;
    const int64_t nextGold = static_cast<int64_t>(wallet_.gold) + static_cast<int64_t>(delta);
    if (nextGold < 0) return false;
    wallet_.gold = static_cast<int>(std::min<int64_t>(nextGold, std::numeric_limits<int>::max()));

    TransactionRecord tx;
    tx.date = todayDateString();
    tx.description = description.empty() ? "PSBox TCG" : description;
    tx.delta = delta;
    tx.currency = Currency::Gold;
    wallet_.transactions.push_back(std::move(tx));
    constexpr size_t kMaxTransactions = 100;
    if (wallet_.transactions.size() > kMaxTransactions) {
        wallet_.transactions.erase(
            wallet_.transactions.begin(),
            wallet_.transactions.begin() + static_cast<std::ptrdiff_t>(wallet_.transactions.size() - kMaxTransactions));
    }
    return true;
}

std::string LoftMap::currentUtcDateString() {
    return todayDateString();
}

bool LoftMap::recordActiveUsageSeconds(int seconds, const std::string& activityName,
                                       int* outGoldEarned, std::string_view utcDateOverride) {
    return recordActiveUsageSeconds(seconds, seconds, activityName, outGoldEarned, utcDateOverride);
}

bool LoftMap::recordActiveUsageSeconds(int seconds, int goldEligibleSeconds, const std::string& activityName,
                                       int* outGoldEarned, std::string_view utcDateOverride) {
    if (outGoldEarned) *outGoldEarned = 0;
    if (seconds < 0 || goldEligibleSeconds < 0) return false;
    const int64_t nextSec = static_cast<int64_t>(wallet_.totalPlaySeconds) + static_cast<int64_t>(seconds);
    wallet_.totalPlaySeconds = static_cast<int>(std::min<int64_t>(nextSec, std::numeric_limits<int>::max()));

    const std::string today = utcDateOverride.empty() ? todayDateString() : std::string(utcDateOverride);
    if (wallet_.passiveGoldUtcDate != today) {
        if (wallet_.passiveGoldEarnedToday >= kPassiveDailyGoldCap) {
            wallet_.activeGoldRemainderSeconds = 0;
        }
        wallet_.passiveGoldUtcDate = today;
        wallet_.passiveGoldEarnedToday = 0;
    }

    const int remainingCap = std::max(0, kPassiveDailyGoldCap - wallet_.passiveGoldEarnedToday);
    if (remainingCap <= 0) {
        wallet_.activeGoldRemainderSeconds = 0;
        return false;
    }

    const int64_t eligible = static_cast<int64_t>(wallet_.activeGoldRemainderSeconds) + goldEligibleSeconds;
    const int64_t rawIntervals = eligible / kPassiveGoldIntervalSeconds;
    wallet_.activeGoldRemainderSeconds = static_cast<int>(eligible % kPassiveGoldIntervalSeconds);
    if (rawIntervals <= 0) return false;

    const int earnedGold = static_cast<int>(std::min<int64_t>(rawIntervals, remainingCap));
    wallet_.passiveGoldEarnedToday += earnedGold;
    if (wallet_.passiveGoldEarnedToday >= kPassiveDailyGoldCap) {
        wallet_.activeGoldRemainderSeconds = 0;
    }

    const int64_t nextGold = static_cast<int64_t>(wallet_.gold) + static_cast<int64_t>(earnedGold);
    wallet_.gold = static_cast<int>(std::min<int64_t>(nextGold, std::numeric_limits<int>::max()));
    if (outGoldEarned) *outGoldEarned = earnedGold;

    const int creditedMinutes = earnedGold * kPassiveGoldIntervalMinutes;
    TransactionRecord tx;
    tx.date = today;
    tx.description = "Uso ativo: " + (activityName.empty() ? std::string("PSBox") : activityName) +
                     " (" + std::to_string(creditedMinutes) + " min)";
    tx.delta = earnedGold;
    tx.currency = Currency::Gold;
    wallet_.transactions.push_back(std::move(tx));
    constexpr size_t kMaxTransactions = 100;
    if (wallet_.transactions.size() > kMaxTransactions) {
        wallet_.transactions.erase(
            wallet_.transactions.begin(),
            wallet_.transactions.begin() + static_cast<std::ptrdiff_t>(wallet_.transactions.size() - kMaxTransactions));
    }
    return true;
}

bool LoftMap::addActiveUsageMinutes(int minutes, const std::string& activityName,
                                    int* outGoldEarned, std::string_view utcDateOverride) {
    if (minutes <= 0) {
        if (outGoldEarned) *outGoldEarned = 0;
        return false;
    }
    const int clampedSec = static_cast<int>(std::min<int64_t>(
        static_cast<int64_t>(minutes) * 60, std::numeric_limits<int>::max()));
    return recordActiveUsageSeconds(clampedSec, activityName, outGoldEarned, utcDateOverride);
}

std::vector<CartEntry> LoftMap::unownedInRoomStyle(const RoomStyle& draft) const {
    std::vector<CartEntry> cart;
    auto checkSurface = [&](const std::string& kind, const std::string& id) {
        if (isOptionUnlocked(kind, id)) return;
        const SurfaceOptionSpec* spec = findSurfaceOption(kind, id);
        if (!spec) return;
        cart.push_back(CartEntry{kind, spec->id, spec->name, spec->currency, spec->price, 1});
    };

    if (draft.floorPattern != roomStyle_.floorPattern) checkSurface("floor", draft.floorPattern);
    if (draft.wallPattern != roomStyle_.wallPattern) checkSurface("wall", draft.wallPattern);
    if (draft.windowDecor != roomStyle_.windowDecor) checkSurface("winDecor", draft.windowDecor);
    auto color = [&](const std::string& category, const std::string& label, ui::Color value, const char* initial) {
        const auto hex = formatRgbHexKey(value);
        if (hex == initial || isOptionUnlocked("surface_all", category)) return;
        const bool preset = isStandardOutfitPresetColor(value);
        const std::string kind = preset ? "surface_color" : "surface_all";
        const std::string key = preset ? category + ":" + hex : category;
        if (!isOptionUnlocked(kind, key))
            cart.push_back({kind, key, label + (preset ? " " + hex : " (Todas as cores)"), Currency::Gold, preset ? 100 : 1000, 1});
    };
    if (draft.floorColor != roomStyle_.floorColor) color("floor", "Piso", draft.floorColor, "#6B4730");
    if (draft.wallColor != roomStyle_.wallColor) color("wall", "Parede", draft.wallColor, "#283246");
    if (draft.windowDecor != "none" && (draft.windowDecor != roomStyle_.windowDecor || draft.curtainColor != roomStyle_.curtainColor))
        color("winDecor", "Cortina", draft.curtainColor, "#3B82F6");
    return cart;
}

namespace {

struct AvatarPiece {
    const char* category;
    std::string AvatarConfig::*style;
    ui::Color AvatarConfig::*color;
    std::array<ui::Color, 2> freeColors;
};

constexpr AvatarPiece kAvatarPieces[] = {
    {"hair", &AvatarConfig::hairStyle, &AvatarConfig::hairColor, {ui::rgba(82, 51, 34), ui::rgba(36, 25, 20)}},
    {"outfit", &AvatarConfig::outfitStyle, &AvatarConfig::outfitColor, {ui::rgba(40, 50, 70), ui::rgba(40, 50, 70)}},
    {"pants", &AvatarConfig::pantsStyle, &AvatarConfig::pantsColor, {ui::rgba(58, 75, 104), ui::rgba(40, 50, 70)}},
    {"shoe", &AvatarConfig::shoeStyle, &AvatarConfig::shoeColor, {ui::rgba(226, 232, 240), ui::rgba(226, 232, 240)}},
    {"accessory", &AvatarConfig::accessoryStyle, &AvatarConfig::accessoryColor, {ui::rgba(36, 43, 59), ui::rgba(30, 41, 59)}},
};

constexpr std::array<std::string_view, 16> kHairColors = {
    "#241914", "#14161C", "#523322", "#6E4228", "#C28B3C", "#EBD598", "#B8471E", "#DC2626",
    "#94A3B8", "#E2E8F0", "#2563EB", "#06B6D4", "#10B981", "#EC4899", "#8B5CF6", "#F59E0B"
};

} // namespace

std::optional<CartEntry> LoftMap::pendingAvatarColor(const std::string& category, const AvatarConfig& draft) const {
    for (const auto& piece : kAvatarPieces) {
        if (category != piece.category) continue;
        const auto& id = draft.*piece.style;
        const auto* spec = findAvatarOption(category, id);
        if (!spec || spec->defaultUnlocked || (category == "hair" && id == "bald") ||
            (category == "accessory" && id == "santa_beard")) return {};
        const auto color = draft.*piece.color;
        const auto sameRgb = [&](ui::Color other) { return ((color ^ other) & 0xffffffu) == 0; };
        const bool isCostume = (category == "outfit" && isFullCostumeOutfit(id));
        if ((!isCostume && std::any_of(piece.freeColors.begin(), piece.freeColors.end(), sameRgb)) ||
            (id == avatarConfig_.*piece.style && sameRgb(avatarConfig_.*piece.color))) return {};

        const bool hair = category == "hair";
        const auto hex = formatRgbHexKey(color);
        const auto& bundle = hair ? std::string("all") : id;
        if (isOptionUnlocked(category + "_all", bundle)) return {};
        const bool preset = hair ? std::find(kHairColors.begin(), kHairColors.end(), hex) != kHairColors.end()
                                 : isStandardOutfitPresetColor(color);
        const auto kind = category + (preset ? "_color" : "_all");
        const auto key = preset ? (hair ? hex : id + ":" + hex) : bundle;
        if (isOptionUnlocked(kind, key)) return {};
        const int unitPrice = isCostume
            ? (preset ? spec->price : outfitAllColorsBundlePrice(id))
            : (preset ? 100 : 1000);
        return CartEntry{kind, key, spec->name + (preset ? " " + hex : " (Todas as cores)"),
                         Currency::Gold, unitPrice, 1};
    }
    return {};
}

std::vector<CartEntry> LoftMap::unownedInAvatarConfig(const AvatarConfig& draft) const {
    std::vector<CartEntry> cart;
    auto style = [&](const std::string& category, const std::string& id, const std::string& previous) {
        if (id == previous || isOptionUnlocked(category, id)) return;
        if (const auto* spec = findAvatarOption(category, id))
            cart.push_back({category, id, spec->name, spec->currency, spec->price, 1});
    };
    style("eye", draft.eyeStyle, avatarConfig_.eyeStyle);
    style("mouth", draft.mouthStyle, avatarConfig_.mouthStyle);
    for (const auto& piece : kAvatarPieces) {
        const bool isCostume = (std::string_view(piece.category) == "outfit" && isFullCostumeOutfit(draft.*piece.style));
        if (!isCostume) {
            style(piece.category, draft.*piece.style, avatarConfig_.*piece.style);
        }
        if (auto color = pendingAvatarColor(piece.category, draft)) cart.push_back(*color);
    }
    return cart;
}

bool LoftMap::checkoutCart(const std::vector<CartEntry>& cart) {
    int64_t totalGold = 0;

    for (const auto& entry : cart) {
        if (entry.qty <= 0) continue;
        if (entry.unitPrice < 0) return false;
        totalGold += static_cast<int64_t>(entry.unitPrice) * static_cast<int64_t>(entry.qty);
    }

    if (totalGold > static_cast<int64_t>(wallet_.gold)) {
        return false;
    }

    wallet_.gold -= static_cast<int>(totalGold);

    const std::string today = todayDateString();
    for (const auto& entry : cart) {
        if (entry.qty <= 0) continue;
        if (entry.kind == "furn") {
            addInventory(encodeFurnitureVariantKey(entry.id, entry.primaryColor, entry.secondaryColor), entry.qty);
        } else {
            unlockOption(entry.kind, entry.id);
        }

        TransactionRecord tx;
        tx.date = today;
        tx.description = "Compra: " + (entry.name.empty() ? entry.id : entry.name);
        if (entry.qty > 1) {
            tx.description += " x" + std::to_string(entry.qty);
        }
        tx.delta = -(entry.unitPrice * entry.qty);
        tx.currency = Currency::Gold;
        wallet_.transactions.push_back(std::move(tx));
    }

    return true;
}

int LoftMap::inventoryCount(const std::string& catalogId) const {
    auto it = inventory_.find(catalogId);
    return it != inventory_.end() ? it->second : 0;
}

void LoftMap::addInventory(const std::string& catalogId, int delta) {
    if (delta == 0) return;
    const int next = inventoryCount(catalogId) + delta;
    if (next <= 0) {
        inventory_.erase(catalogId);
    } else {
        inventory_[catalogId] = next;
    }
}

int LoftMap::inventoryTotalCountForCatalog(const std::string& catalogId) const {
    if (catalogId.empty()) return 0;
    int total = 0;
    std::string baseId;
    ui::Color c1 = 0, c2 = 0;
    for (const auto& [key, qty] : inventory_) {
        if (qty <= 0) continue;
        if (decodeFurnitureVariantKey(key, baseId, c1, c2) && baseId == catalogId) {
            total += qty;
        }
    }
    return total;
}

bool LoftMap::ownsFurniture(const std::string& catalogId) const {
    return inventoryTotalCountForCatalog(catalogId) > 0 ||
           std::any_of(placedItems_.begin(), placedItems_.end(),
                       [&](const PlacedItem& item) { return item.catalogId == catalogId; });
}

int LoftMap::sellRefundForInventoryKey(const std::string& key) const {
    if (key.empty()) return 0;
    std::string catalogId;
    ui::Color c1 = 0, c2 = 0;
    int usesLeft = -1;
    if (!decodeFurnitureVariantKey(key, catalogId, c1, c2, &usesLeft)) {
        return 0;
    }
    const FurnitureSpec* spec = findFurnitureSpec(catalogId);
    if (!spec) return 0;

    const int starterGrant = starterFurnitureGrantCount(catalogId);
    if (starterGrant > 0) {
        const auto placed = std::count_if(placedItems_.begin(), placedItems_.end(),
            [&](const PlacedItem& p) { return p.catalogId == catalogId; });
        if (inventoryTotalCountForCatalog(catalogId) + placed <= starterGrant) return 0;
    }
    return std::max(1, spec->price / 4);
}

bool LoftMap::sellInventoryItem(const std::string& key, int& outGoldEarned) {
    outGoldEarned = 0;
    if (inventoryCount(key) <= 0) return false;

    const int refund = sellRefundForInventoryKey(key);
    if (refund <= 0) return false;

    addInventory(key, -1);

    const int64_t nextGold = static_cast<int64_t>(wallet_.gold) + static_cast<int64_t>(refund);
    wallet_.gold = static_cast<int>(std::min<int64_t>(nextGold, std::numeric_limits<int>::max()));
    outGoldEarned = refund;

    std::string catalogId;
    ui::Color c1 = 0, c2 = 0;
    decodeFurnitureVariantKey(key, catalogId, c1, c2);
    const FurnitureSpec* spec = findFurnitureSpec(catalogId);

    TransactionRecord tx;
    tx.date = todayDateString();
    tx.description = "Venda: " + (spec ? spec->name : catalogId);
    tx.delta = refund;
    tx.currency = Currency::Gold;
    wallet_.transactions.push_back(std::move(tx));
    constexpr size_t kMaxTransactions = 100;
    if (wallet_.transactions.size() > kMaxTransactions) {
        wallet_.transactions.erase(
            wallet_.transactions.begin(),
            wallet_.transactions.begin() + static_cast<std::ptrdiff_t>(wallet_.transactions.size() - kMaxTransactions));
    }
    return true;
}

bool LoftMap::loadFromJson(const std::string& jsonString) {
    auto parsed = json::parse(jsonString);
    if (!parsed || !parsed->isObject()) return false;
    const json::Value& root = *parsed;

    // Support Etapa 1 basic tiled/Godot map JSON format:
    // {tileWidth, tileHeight, mapWidth, mapHeight, colliders, interactives}
    const bool isBasicMapFormat =
        root.has("colliders") && root["colliders"].isArray() && !root.has("placedItems");

    if (isBasicMapFormat) {
        const int w = static_cast<int>(root["mapWidth"].asInt(root["width"].asInt(kMapWidth)));
        const int h = static_cast<int>(root["mapHeight"].asInt(root["height"].asInt(kMapHeight)));
        const int tw = static_cast<int>(root["tileWidth"].asInt(kTileSize));
        const int th = static_cast<int>(root["tileHeight"].asInt(kTileSize));
        if (w <= 0 || h <= 0 || tw <= 0 || th <= 0) return false;

        width_ = w;
        height_ = h;
        tileWidth_ = tw;
        tileHeight_ = th;
        hasCustomColliderGrid_ = true;
        placedItems_.clear();
        inventory_.erase(kKartCartridgeId);

        const auto& rawColliders = root["colliders"].items();
        const size_t cellCount = static_cast<size_t>(width_) * static_cast<size_t>(height_);
        colliders_.assign(cellCount, 0);
        const size_t copyCount = std::min(cellCount, rawColliders.size());
        for (size_t i = 0; i < copyCount; ++i) {
            colliders_[i] = rawColliders[i].asInt(0) != 0 ? 1 : 0;
        }

        if (root["interactives"].isArray()) {
            int idx = 1;
            for (const auto& obj : root["interactives"].items()) {
                if (!obj.isObject()) continue;
                PlacedItem item;
                item.uid = "map_" + std::to_string(idx++);
                item.catalogId = obj["id"].str(obj["catalogId"].str());
                item.tx = static_cast<int>(obj["tileX"].asInt(obj["tx"].asInt(0)));
                item.ty = static_cast<int>(obj["tileY"].asInt(obj["ty"].asInt(0)));
                item.rot = normalizeRot(static_cast<int>(obj["rot"].asInt(0)));
                if (const auto* spec = findFurnitureSpec(item.catalogId)) {
                    item.usesLeft = spec->consumable.enabled ? spec->consumable.maxUses
                                                             : (isWallTvId(item.catalogId) ? 0 : -1);
                }
                if (!item.catalogId.empty()) {
                    placedItems_.push_back(std::move(item));
                }
            }
        }
        return true;
    }

    // Full LoftMap JSON profile format
    LoftMap next;
    // Profile files missing the inventory or room keep their legacy defaults.
    next.inventory_.erase(kKartCartridgeId);
    if (!root["placedItems"].isArray()) {
        std::erase_if(next.placedItems_, [](const PlacedItem& item) { return item.inRackConsoleSlot; });
        next.placedItems_.push_back(PlacedItem{"arcade_kart", "arcade_kart", 15, 2, 0, false, "", -1});
    }
    next.width_ = std::max(1, static_cast<int>(root["width"].asInt(root["mapWidth"].asInt(kMapWidth))));
    const int loadedHeight = std::max(1, static_cast<int>(root["height"].asInt(root["mapHeight"].asInt(kMapHeight))));
    const bool migratedTallerRoom = (loadedHeight > kMapHeight);
    next.height_ = migratedTallerRoom ? kMapHeight : loadedHeight;
    next.tileWidth_ = std::max(1, static_cast<int>(root["tileWidth"].asInt(kTileSize)));
    next.tileHeight_ = std::max(1, static_cast<int>(root["tileHeight"].asInt(kTileSize)));
    next.nextUidCounter_ = std::max(1, static_cast<int>(root["nextUidCounter"].asInt(100)));

    if (root["wallet"].isObject()) {
        const auto& w = root["wallet"];
        next.wallet_.gamertag = w["gamertag"].str(next.wallet_.gamertag);

        const bool hasGold = w.has("gold") && w["gold"].isNumber();
        const bool hasPoints = w.has("points") && w["points"].isNumber();
        if (hasGold || hasPoints) {
            const int64_t kMaxGold = std::numeric_limits<int>::max();
            const int64_t baseGold = hasGold ? std::max<int64_t>(0, w["gold"].asInt(0)) : 0;
            const int64_t legacyPoints = hasPoints ? std::max<int64_t>(0, w["points"].asInt(0)) : 0;
            next.wallet_.gold = static_cast<int>(std::min<int64_t>(
                std::min<int64_t>(baseGold, kMaxGold) + std::min<int64_t>(legacyPoints, kMaxGold),
                kMaxGold));
        }

        next.wallet_.totalPlaySeconds = std::max(0, static_cast<int>(w["totalPlaySeconds"].asInt(0)));
        const int legacyRemainder = next.wallet_.totalPlaySeconds % kPassiveGoldIntervalSeconds;
        next.wallet_.activeGoldRemainderSeconds = static_cast<int>(
            std::clamp<int64_t>(w["activeGoldRemainderSeconds"].asInt(legacyRemainder),
                                0, kPassiveGoldIntervalSeconds - 1));
        next.wallet_.passiveGoldUtcDate = w["passiveGoldUtcDate"].str();
        next.wallet_.passiveGoldEarnedToday = static_cast<int>(
            std::clamp<int64_t>(w["passiveGoldEarnedToday"].asInt(0), 0, kPassiveDailyGoldCap));
        if (next.wallet_.passiveGoldEarnedToday >= kPassiveDailyGoldCap) {
            next.wallet_.activeGoldRemainderSeconds = 0;
        }
        next.wallet_.minigameGoldUtcDate = w["minigameGoldUtcDate"].str();
        next.wallet_.minigameGoldEarnedToday = static_cast<int>(
            std::clamp<int64_t>(w["minigameGoldEarnedToday"].asInt(0), 0, kMinigameDailyGoldCap));
        next.wallet_.minigameHourlyAwards.clear();
        if (w["minigameHourlyAwards"].isArray()) {
            for (const auto& entry : w["minigameHourlyAwards"].items()) {
                if (!entry.isArray() || entry.size() != 2) continue;
                const int64_t ts = entry[0].asInt(0);
                const int amt = static_cast<int>(std::clamp<int64_t>(entry[1].asInt(0), 0, kMinigameHourlyGoldCap));
                if (ts > 0 && amt > 0) next.wallet_.minigameHourlyAwards.emplace_back(ts, amt);
            }
        }
        next.wallet_.roomLightOn = w["roomLightOn"].asBool(false);
        next.wallet_.showMatchIndicators = w["showMatchIndicators"].asBool(true);
        next.wallet_.musicEnabled = w["musicEnabled"].asBool(true);
        next.wallet_.avatarName = w["avatarName"].str();
        next.wallet_.accountId = static_cast<int>(w["accountId"].asInt(-1));
        next.wallet_.visitedLoft = w["visitedLoft"].asBool(true);
        next.wallet_.p2pRoomCode = w["p2pRoomCode"].str();
        next.wallet_.transactions.clear();
        if (w["transactions"].isArray()) {
            for (const auto& t : w["transactions"].items()) {
                if (!t.isObject()) continue;
                TransactionRecord rec;
                rec.date = t["date"].str();
                rec.description = t["description"].str();
                rec.delta = static_cast<int>(t["delta"].asInt(0));
                rec.currency = parseCurrency(t["currency"], Currency::Gold);
                next.wallet_.transactions.push_back(std::move(rec));
            }
        }
    }

    if (root["roomStyle"].isObject()) {
        const auto& rs = root["roomStyle"];
        next.roomStyle_.floorPattern = rs["floorPattern"].str(next.roomStyle_.floorPattern);
        next.roomStyle_.floorColor = readColor(rs["floorColor"], next.roomStyle_.floorColor);
        next.roomStyle_.wallPattern = rs["wallPattern"].str(next.roomStyle_.wallPattern);
        next.roomStyle_.wallColor = readColor(rs["wallColor"], next.roomStyle_.wallColor);
        next.roomStyle_.windowDecor = rs["windowDecor"].str(next.roomStyle_.windowDecor);
        next.roomStyle_.curtainColor = readColor(rs["curtainColor"], next.roomStyle_.curtainColor);
    }

    next.applyAvatarJson(root["avatarConfig"]);

    if (root["kartStyle"].isObject()) {
        const auto& ks = root["kartStyle"];
        next.kartStyle_.primaryColor = readColor(ks["primaryColor"], next.kartStyle_.primaryColor);
        next.kartStyle_.secondaryColor = readColor(ks["secondaryColor"], next.kartStyle_.secondaryColor);
        next.kartStyle_.twoChannel = ks["twoChannel"].asBool(next.kartStyle_.twoChannel);
        next.kartStyle_.matchDriverSuit = ks["matchDriverSuit"].asBool(next.kartStyle_.matchDriverSuit);
        next.kartStyle_.retroShader = ks["retroShader"].asBool(next.kartStyle_.retroShader);
    }

    if (root["tcgProfile"].isObject()) {
        const auto& tp = root["tcgProfile"];
        next.tcgProfile_.starterGranted = tp["starterGranted"].asBool(false);
        next.tcgProfile_.showKeywordHints = tp["showKeywordHints"].asBool(true);
        next.tcgProfile_.activeDeckIdx = std::max(0, static_cast<int>(tp["activeDeckIdx"].asInt(0)));
        next.tcgProfile_.wins = std::max(0, static_cast<int>(tp["wins"].asInt(0)));
        next.tcgProfile_.losses = std::max(0, static_cast<int>(tp["losses"].asInt(0)));
        next.tcgProfile_.packsOpened = std::max(0, static_cast<int>(tp["packsOpened"].asInt(0)));
        next.tcgProfile_.tutorialCompletedLessons.clear();
        if (tp["tutorialCompletedLessons"].isArray()) {
            for (const auto& lv : tp["tutorialCompletedLessons"].items()) {
                const std::string lid = lv.str();
                if (!lid.empty() &&
                    std::find(next.tcgProfile_.tutorialCompletedLessons.begin(),
                              next.tcgProfile_.tutorialCompletedLessons.end(), lid) ==
                        next.tcgProfile_.tutorialCompletedLessons.end()) {
                    next.tcgProfile_.tutorialCompletedLessons.push_back(lid);
                }
            }
        }
        next.tcgProfile_.cardStats.clear();
        if (tp["cardStats"].isArray()) {
            for (const auto& sv : tp["cardStats"].items()) {
                if (!sv.isObject()) continue;
                const std::string cid = sv["id"].str();
                if (cid.empty()) continue;
                tcg::TcgCardPerfStats st;
                st.kills = std::max(0, static_cast<int>(sv["k"].asInt(0)));
                st.deaths = std::max(0, static_cast<int>(sv["d"].asInt(0)));
                st.ties = std::max(0, static_cast<int>(sv["t"].asInt(0)));
                st.matches = std::max(0, static_cast<int>(sv["m"].asInt(0)));
                st.wins = std::max(0, static_cast<int>(sv["w"].asInt(0)));
                next.tcgProfile_.cardStats[cid] = st;
            }
        }
        next.tcgProfile_.weeklyShopWeekKey.clear();
        next.tcgProfile_.weeklyShopBought = {false, false, false};
        if (tp["weeklyShop"].isObject()) {
            const auto& ws = tp["weeklyShop"];
            next.tcgProfile_.weeklyShopWeekKey = ws["weekKey"].str();
            if (ws["bought"].isArray()) {
                const auto& bArr = ws["bought"].items();
                for (size_t i = 0; i < std::min<size_t>(bArr.size(), tcg::kWeeklyShopSlotCount); ++i) {
                    next.tcgProfile_.weeklyShopBought[i] = bArr[i].asBool(false);
                }
            }
        }
        next.tcgProfile_.collection.clear();
        if (tp["collection"].isArray()) {
            for (const auto& ce : tp["collection"].items()) {
                if (!ce.isObject()) continue;
                tcg::TcgCollectionEntry e;
                e.cardId = ce["id"].str();
                e.foil = ce["foil"].asBool(false);
                e.fullArt = ce["fullArt"].asBool(false);
                if (e.fullArt) e.foil = false;
                e.count = static_cast<int>(ce["count"].asInt(0));
                if (!e.cardId.empty() && e.count > 0) {
                    bool merged = false;
                    for (auto& existing : next.tcgProfile_.collection) {
                        if (existing.cardId == e.cardId && existing.foil == e.foil && existing.fullArt == e.fullArt) {
                            existing.count += e.count;
                            merged = true;
                            break;
                        }
                    }
                    if (!merged) {
                        next.tcgProfile_.collection.push_back(std::move(e));
                    }
                }
            }
        }
        next.tcgProfile_.decks.clear();
        if (tp["decks"].isArray()) {
            for (const auto& dk : tp["decks"].items()) {
                if (!dk.isObject()) continue;
                tcg::TcgDeck d;
                d.name = dk["name"].str("Deck");
                if (dk["cards"].isArray()) {
                    for (const auto& dc : dk["cards"].items()) {
                        if (!dc.isObject()) continue;
                        tcg::TcgCardVariantKey ck;
                        ck.cardId = dc["id"].str();
                        ck.foil = dc["foil"].asBool(false);
                        ck.fullArt = dc["fullArt"].asBool(false);
                        if (ck.fullArt) ck.foil = false;
                        if (!ck.cardId.empty()) d.cards.push_back(std::move(ck));
                    }
                }
                next.tcgProfile_.decks.push_back(std::move(d));
            }
        }
    }

    if (root["placedItems"].isArray()) {
        next.placedItems_.clear();
        for (const auto& pi : root["placedItems"].items()) {
            if (!pi.isObject()) continue;
            PlacedItem item;
            item.uid = pi["uid"].str();
            item.catalogId = pi["catalogId"].str();
            if (item.catalogId.empty() || isRetiredCatalogId(item.catalogId)) continue;
            if (item.uid.empty()) {
                item.uid = "item_" + std::to_string(next.nextUidCounter_++);
            }
            item.tx = static_cast<int>(pi["tx"].asInt(0));
            item.ty = static_cast<int>(pi["ty"].asInt(0));
            const int rStates = itemRotationStates(item.catalogId);
            const int rawRot = static_cast<int>(pi["rot"].asInt(0));
            item.rot = ((rawRot % rStates) + rStates) % rStates;
            item.onSurface = pi["onSurface"].asBool(false);
            item.parentUid = pi["parentUid"].str();
            item.inRackConsoleSlot = item.onSurface && !item.parentUid.empty() &&
                                     isConsolePropId(item.catalogId) &&
                                     pi["slot"].asString() == kRackConsoleSlot;
            item.usesLeft = static_cast<int>(pi["usesLeft"].asInt(-1));
            item.closed = pi["closed"].asBool(false);
            item.primaryColor = readColor(pi["primaryColor"], 0);
            item.secondaryColor = readColor(pi["secondaryColor"], 0);
            if (item.catalogId == "trophy_wall" && item.ty == 2) {
                item.ty = 1; // Migrate wall-mounted trophy showcase cleanly onto back wall
            }
            if (migratedTallerRoom && !item.onSurface) {
                const auto [dw, dh] = rotatedItemDims(item.catalogId, item.rot);
                const int maxTy = std::max(1, next.height_ - 1 - dh);
                if (item.ty > maxTy) {
                    item.ty = maxTy;
                }
            }

            if (item.uid.rfind("item_", 0) == 0) {
                int n = 0;
                if (parseNonNegInt(std::string_view(item.uid).substr(5), n) && n >= next.nextUidCounter_) {
                    next.nextUidCounter_ = n + 1;
                }
            }
            next.placedItems_.push_back(std::move(item));
        }
    }

    if (root["inventory"].isObject()) {
        next.inventory_.clear();
        for (const auto& [k, v] : root["inventory"].members()) {
            const int cnt = static_cast<int>(v.asInt(0));
            std::string baseId;
            ui::Color c1 = 0, c2 = 0;
            int loadedUses = -1;
            if (cnt > 0 && decodeFurnitureVariantKey(k, baseId, c1, c2, &loadedUses) &&
                !isRetiredCatalogId(baseId)) {
                const std::string canonKey = encodeFurnitureVariantKey(baseId, c1, c2, loadedUses);
                next.inventory_[canonKey] += cnt;
            }
        }
    }

    const bool legacyUnlocks = root["unlockVersion"].asInt() < 2;
    if (root["unlockedKeys"].isArray()) {
        for (const auto& k : root["unlockedKeys"].items()) {
            if (k.isString() && !k.asString().empty()) {
                const auto key = k.asString();
                if (legacyUnlocks && key.starts_with("outfit:")) {
                    const auto separator = key.find(':', 7);
                    const auto id = key.substr(7, separator == std::string::npos ? separator : separator - 7);
                    const auto* spec = findAvatarOption("outfit", id);
                    if (spec && spec->price > 0) {
                        const auto suffix = separator == std::string::npos ? "all" : key.substr(separator + 1);
                        if (suffix == "all") next.unlockOutfitAllColors(id);
                        else next.unlockOption("outfit_color", id + ":" + suffix);
                        continue;
                    }
                }
                next.unlockedKeys_.insert(key);
            }
        }
    }

    if (root["trophyShowcase"].isArray()) {
        next.trophyShowcase_.fill(TrophyShowcaseSlot{});
        const auto& arr = root["trophyShowcase"].items();
        const size_t n = std::min(arr.size(), next.trophyShowcase_.size());
        for (size_t i = 0; i < n; ++i) {
            const auto& slot = arr[i];
            if (!slot.isObject()) continue;
            TrophyShowcaseSlot ts;
            ts.achievementId = slot["achievementId"].str();
            ts.gameTitle = slot["gameTitle"].str();
            ts.achievementTitle = slot["achievementTitle"].str();
            ts.tier = slot["tier"].str();
            ts.artBg = readColor(slot["artBg"], ts.artBg);
            ts.artAccent = readColor(slot["artAccent"], ts.artAccent);
            next.trophyShowcase_[i] = std::move(ts);
        }
    }

    next.rebuildColliders();
    *this = std::move(next);
    return true;
}

AvatarConfig LoftMap::avatarFromJson(const json::Value& ac, AvatarConfig config) {
    if (!ac.isObject()) return config;
    config.bodyType = ac["bodyType"].str(config.bodyType);
    config.skinColor = readColor(ac["skinColor"], config.skinColor);
    config.hairStyle = ac["hairStyle"].str(config.hairStyle);
    config.hairColor = readColor(ac["hairColor"], config.hairColor);
    config.eyeStyle = ac["eyeStyle"].str(config.eyeStyle);
    config.eyeColor = readColor(ac["eyeColor"], config.eyeColor);
    config.mouthStyle = ac["mouthStyle"].str(config.mouthStyle);
    config.outfitStyle = ac["outfitStyle"].str(config.outfitStyle);
    config.outfitColor = readColor(ac["outfitColor"], config.outfitColor);
    config.pantsStyle = ac["pantsStyle"].str(config.pantsStyle);
    config.pantsColor = readColor(ac["pantsColor"], config.pantsColor);
    config.shoeStyle = ac["shoeStyle"].str(config.shoeStyle);
    config.shoeColor = readColor(ac["shoeColor"], config.shoeColor);
    config.accessoryStyle = ac["accessoryStyle"].str(config.accessoryStyle);
    config.accessoryColor = readColor(ac["accessoryColor"], config.accessoryColor);
    if (config.eyeStyle == "glasses") {
        config.eyeStyle = "classic";
        if (config.accessoryStyle.empty() || config.accessoryStyle == "none") {
            config.accessoryStyle = "glasses";
        }
    }
    return config;
}

void LoftMap::applyAvatarJson(const json::Value& ac) {
    avatarConfig_ = avatarFromJson(ac, avatarConfig_);
}

json::Value LoftMap::avatarJson(const AvatarConfig& config) {
    json::Value acVal = json::Value::object();
    acVal.set("bodyType", config.bodyType);
    acVal.set("skinColor", static_cast<int64_t>(config.skinColor));
    acVal.set("hairStyle", config.hairStyle);
    acVal.set("hairColor", static_cast<int64_t>(config.hairColor));
    acVal.set("eyeStyle", config.eyeStyle);
    acVal.set("eyeColor", static_cast<int64_t>(config.eyeColor));
    acVal.set("mouthStyle", config.mouthStyle);
    acVal.set("outfitStyle", config.outfitStyle);
    acVal.set("outfitColor", static_cast<int64_t>(config.outfitColor));
    acVal.set("pantsStyle", config.pantsStyle);
    acVal.set("pantsColor", static_cast<int64_t>(config.pantsColor));
    acVal.set("shoeStyle", config.shoeStyle);
    acVal.set("shoeColor", static_cast<int64_t>(config.shoeColor));
    acVal.set("accessoryStyle", config.accessoryStyle);
    acVal.set("accessoryColor", static_cast<int64_t>(config.accessoryColor));
    return acVal;
}

std::string LoftMap::saveToJson() const {
    json::Value root = json::Value::object();
    root.set("width", width_);
    root.set("height", height_);
    root.set("tileWidth", tileWidth_);
    root.set("tileHeight", tileHeight_);
    root.set("nextUidCounter", nextUidCounter_);

    json::Value walletVal = json::Value::object();
    walletVal.set("gamertag", wallet_.gamertag);
    walletVal.set("gold", wallet_.gold);
    walletVal.set("totalPlaySeconds", wallet_.totalPlaySeconds);
    walletVal.set("activeGoldRemainderSeconds", wallet_.activeGoldRemainderSeconds);
    walletVal.set("passiveGoldUtcDate", wallet_.passiveGoldUtcDate);
    walletVal.set("passiveGoldEarnedToday", wallet_.passiveGoldEarnedToday);
    walletVal.set("minigameGoldUtcDate", wallet_.minigameGoldUtcDate);
    walletVal.set("minigameGoldEarnedToday", wallet_.minigameGoldEarnedToday);
    json::Value hourlyArr = json::Value::array();
    for (const auto& entry : wallet_.minigameHourlyAwards) {
        if (entry.first <= 0 || entry.second <= 0) continue;
        json::Value pair = json::Value::array();
        pair.push(static_cast<int64_t>(entry.first));
        pair.push(entry.second);
        hourlyArr.push(std::move(pair));
    }
    walletVal.set("minigameHourlyAwards", std::move(hourlyArr));
    walletVal.set("roomLightOn", wallet_.roomLightOn);
    walletVal.set("showMatchIndicators", wallet_.showMatchIndicators);
    walletVal.set("musicEnabled", wallet_.musicEnabled);
    if (!wallet_.avatarName.empty()) walletVal.set("avatarName", wallet_.avatarName);
    if (wallet_.accountId >= 0) walletVal.set("accountId", wallet_.accountId);
    walletVal.set("visitedLoft", wallet_.visitedLoft);
    walletVal.set("p2pRoomCode", wallet_.p2pRoomCode);

    json::Value txArr = json::Value::array();
    for (const auto& tx : wallet_.transactions) {
        json::Value txVal = json::Value::object();
        txVal.set("date", tx.date);
        txVal.set("description", tx.description);
        txVal.set("delta", tx.delta);
        txVal.set("currency", currencyToString(tx.currency));
        txArr.push(std::move(txVal));
    }
    walletVal.set("transactions", std::move(txArr));
    root.set("wallet", std::move(walletVal));

    json::Value rsVal = json::Value::object();
    rsVal.set("floorPattern", roomStyle_.floorPattern);
    rsVal.set("floorColor", static_cast<int64_t>(roomStyle_.floorColor));
    rsVal.set("wallPattern", roomStyle_.wallPattern);
    rsVal.set("wallColor", static_cast<int64_t>(roomStyle_.wallColor));
    rsVal.set("windowDecor", roomStyle_.windowDecor);
    rsVal.set("curtainColor", static_cast<int64_t>(roomStyle_.curtainColor));
    root.set("roomStyle", std::move(rsVal));

    root.set("avatarConfig", avatarJson());

    json::Value ksVal = json::Value::object();
    ksVal.set("primaryColor", static_cast<int64_t>(kartStyle_.primaryColor));
    ksVal.set("secondaryColor", static_cast<int64_t>(kartStyle_.secondaryColor));
    ksVal.set("twoChannel", kartStyle_.twoChannel);
    ksVal.set("matchDriverSuit", kartStyle_.matchDriverSuit);
    ksVal.set("retroShader", kartStyle_.retroShader);
    root.set("kartStyle", std::move(ksVal));

    json::Value tcgVal = json::Value::object();
    tcgVal.set("starterGranted", tcgProfile_.starterGranted);
    tcgVal.set("showKeywordHints", tcgProfile_.showKeywordHints);
    tcgVal.set("activeDeckIdx", tcgProfile_.activeDeckIdx);
    tcgVal.set("wins", tcgProfile_.wins);
    tcgVal.set("losses", tcgProfile_.losses);
    tcgVal.set("packsOpened", tcgProfile_.packsOpened);
    if (!tcgProfile_.tutorialCompletedLessons.empty()) {
        json::Value tutArr = json::Value::array();
        for (const auto& lid : tcgProfile_.tutorialCompletedLessons) {
            if (!lid.empty()) tutArr.push(lid);
        }
        tcgVal.set("tutorialCompletedLessons", std::move(tutArr));
    }
    if (!tcgProfile_.cardStats.empty()) {
        json::Value csArr = json::Value::array();
        for (const auto& [cid, st] : tcgProfile_.cardStats) {
            if (cid.empty()) continue;
            json::Value so = json::Value::object();
            so.set("id", cid);
            if (st.kills > 0) so.set("k", st.kills);
            if (st.deaths > 0) so.set("d", st.deaths);
            if (st.ties > 0) so.set("t", st.ties);
            if (st.matches > 0) so.set("m", st.matches);
            if (st.wins > 0) so.set("w", st.wins);
            csArr.push(std::move(so));
        }
        tcgVal.set("cardStats", std::move(csArr));
    }
    if (!tcgProfile_.weeklyShopWeekKey.empty()) {
        json::Value wsVal = json::Value::object();
        wsVal.set("weekKey", tcgProfile_.weeklyShopWeekKey);
        json::Value bArr = json::Value::array();
        for (bool b : tcgProfile_.weeklyShopBought) bArr.push(b);
        wsVal.set("bought", std::move(bArr));
        tcgVal.set("weeklyShop", std::move(wsVal));
    }
    json::Value colArr = json::Value::array();
    for (const auto& e : tcgProfile_.collection) {
        if (e.cardId.empty() || e.count <= 0) continue;
        json::Value co = json::Value::object();
        co.set("id", e.cardId);
        if (e.foil && !e.fullArt) co.set("foil", true);
        if (e.fullArt) co.set("fullArt", true);
        co.set("count", e.count);
        colArr.push(std::move(co));
    }
    tcgVal.set("collection", std::move(colArr));
    json::Value deckArr = json::Value::array();
    for (const auto& d : tcgProfile_.decks) {
        json::Value dk = json::Value::object();
        dk.set("name", d.name);
        json::Value dcArr = json::Value::array();
        for (const auto& ck : d.cards) {
            json::Value cko = json::Value::object();
            cko.set("id", ck.cardId);
            if (ck.foil && !ck.fullArt) cko.set("foil", true);
            if (ck.fullArt) cko.set("fullArt", true);
            dcArr.push(std::move(cko));
        }
        dk.set("cards", std::move(dcArr));
        deckArr.push(std::move(dk));
    }
    tcgVal.set("decks", std::move(deckArr));
    root.set("tcgProfile", std::move(tcgVal));

    json::Value placedArr = json::Value::array();
    for (const auto& item : placedItems_) {
        json::Value pi = json::Value::object();
        pi.set("uid", item.uid);
        pi.set("catalogId", item.catalogId);
        pi.set("tx", item.tx);
        pi.set("ty", item.ty);
        pi.set("rot", item.rot);
        pi.set("onSurface", item.onSurface);
        pi.set("parentUid", item.parentUid);
        if (item.inRackConsoleSlot) pi.set("slot", kRackConsoleSlot);
        pi.set("usesLeft", item.usesLeft);
        if (item.closed) {
            pi.set("closed", true);
        }
        if (item.primaryColor != 0) {
            pi.set("primaryColor", static_cast<int64_t>(item.primaryColor));
        }
        if (item.secondaryColor != 0) {
            pi.set("secondaryColor", static_cast<int64_t>(item.secondaryColor));
        }
        placedArr.push(std::move(pi));
    }
    root.set("placedItems", std::move(placedArr));

    json::Value invVal = json::Value::object();
    for (const auto& [k, v] : inventory_) {
        if (v > 0) invVal.set(k, v);
    }
    root.set("inventory", std::move(invVal));

    json::Value unlockedArr = json::Value::array();
    for (const auto& k : unlockedKeys_) {
        unlockedArr.push(k);
    }
    root.set("unlockVersion", 2);
    root.set("unlockedKeys", std::move(unlockedArr));

    json::Value trophyArr = json::Value::array();
    for (const auto& slot : trophyShowcase_) {
        json::Value ts = json::Value::object();
        ts.set("achievementId", slot.achievementId);
        ts.set("gameTitle", slot.gameTitle);
        ts.set("achievementTitle", slot.achievementTitle);
        ts.set("tier", slot.tier);
        ts.set("artBg", static_cast<int64_t>(slot.artBg));
        ts.set("artAccent", static_cast<int64_t>(slot.artAccent));
        trophyArr.push(std::move(ts));
    }
    root.set("trophyShowcase", std::move(trophyArr));

    return root.dump();
}

bool LoftMap::loadFromFile(const std::string& filePath) {
    std::string content;
    if (!fs::readFile(filePath, content)) return false;
    return loadFromJson(content);
}

bool LoftMap::saveToFile(const std::string& filePath) const {
    if (!fs::makeDirsForFile(filePath)) return false;
    return fs::writeFileAtomic(filePath, saveToJson());
}

} // namespace xc::loft
