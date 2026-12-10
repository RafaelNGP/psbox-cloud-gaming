// SPDX-License-Identifier: GPL-3.0-or-later
#include "loft/minigames/cards/poker_engine.h"

#include "loft/minigames/kart/kart_engine.h"

#include <cstdint>
#include <iostream>
#include <string>

using namespace xc::loft::cards;

int replayPoker(uint32_t seed, unsigned count) {
    if (count == 0 || count > 2048) return 1;

    PokerEngine poker(seed);
    poker.updateBots();
    for (unsigned i = 0; i < count; ++i) {
        int action = 0;
        int amount = 0;
        if (!(std::cin >> action >> amount) || poker.isMatchOver() ||
            action < -1 || action > static_cast<int>(PokerActionType::AllIn) ||
            amount < 0 || amount > 4000) return 1;

        const bool accepted = action == -1
            ? poker.startNextHand()
            : poker.submitAction(0, {static_cast<PokerActionType>(action), amount});
        if (!accepted) return 1;
        poker.updateBots();
    }

    std::string extra;
    if (std::cin >> extra || !poker.isMatchOver()) return 1;
    std::cout << poker.consumePendingWinGold() << '\n';
    return 0;
}


int replayKart(uint32_t seed, unsigned count, unsigned maxRuns, unsigned maxFrames) {
    using namespace xc::loft::kart;
    int difficulty = 0;
    if (count == 0 || count > maxRuns || !(std::cin >> difficulty) ||
        difficulty < 0 || difficulty > 2) return 1;
    KartEngine kart;
    kart.startChampionship({}, "Player", {}, seed, 3, static_cast<KartDifficulty>(difficulty), 3.6f);
    unsigned frames = 0;
    for (unsigned i = 0; i < count; ++i) {
        int micros = 0, steering = 0;
        unsigned flags = 0, repeats = 0;
        if (!(std::cin >> micros >> steering >> flags >> repeats) || kart.isCupComplete() ||
            micros < -1 || micros > 50000 || steering < -127 || steering > 127 ||
            flags > 15 || repeats < 1 || repeats > 65535) return 1;
        if (micros <= 0) {
            if (repeats != 1 || steering != 0 || flags != 0) return 1;
            if (micros == -1) {
                if (!kart.isIntro()) return 1;
                kart.skipIntro();
            } else if (!kart.advanceToNextCupRace()) {
                return 1;
            }
            continue;
        }
        frames += repeats;
        if (frames > maxFrames) return 1;
        KartInput input{steering / 127.0f, bool(flags & 1), bool(flags & 2), bool(flags & 4), bool(flags & 8)};
        for (unsigned tick = 0; tick < repeats; ++tick) {
            if (kart.isFinished()) return 1;
            kart.step(micros / 1000000.0f, input);
        }
    }
    std::string extra;
    if (std::cin >> extra || !kart.isCupComplete()) return 1;
    std::cout << kart.championshipGold() << '\n';
    return 0;
}

int replayTcg(uint32_t seed, unsigned count, bool hasOpponent);
int replayTcgPvp(uint32_t seed, unsigned count);

int main() {
    std::string game;
    uint32_t seed = 0;
    unsigned count = 0;
    if (!(std::cin >> game >> seed >> count) || seed == 0) return 1;
    if (game == "poker") return replayPoker(seed, count);
    if (game == "kart") return replayKart(seed, count, 16000u, 100000u);
    if (game == "kart7") return replayKart(seed, count, 24000u, 150000u);
    if (game == "tcg" || game == "tcg2") return replayTcg(seed, count, game == "tcg2");
    if (game == "tcg_pvp") return replayTcgPvp(seed, count);
    return 1;
}
