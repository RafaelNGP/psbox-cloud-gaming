// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "loft/minigames/tcg/tcg_engine.h"

namespace xc::loft::tcg {

enum class DuelMove : int {
    Stage, EndTurn, AiStep, Field, Spell, Reserve, Attach, Equipment,
    Summon, Trap, Ability, Attack, Respond, Concede, Mulligan
};

bool executeDuelMove(TcgEngine& engine, DuelMove move, int first = -1, int second = -1, int third = -2);

} // namespace xc::loft::tcg
