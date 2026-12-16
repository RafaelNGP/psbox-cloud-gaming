#!/usr/bin/env python3
"""PSBox TCG Set Power Budget & Tier Balance Auditor.

Computes a stat-equivalent Power Score and Cost-Adjusted Net Efficiency for every
creature card in cards.json, grouped by rarity tier and element, highlighting
outliers (|delta| > 450 vs. tier average).
"""

import argparse
import json
import os
import sys
from collections import defaultdict

KW_VALUES = {
    "guard": 350,
    "rush": 350,
    "pierce": 250,
    "stealth": 450,
    "lifesteal": 350,
    "freeze": 450,
}

COST_STEP = 700
OUTLIER_THRESHOLD = 450


def effect_value(card: dict) -> int:
    eff = card.get("effectId") or "none"
    p1 = card.get("effectParam") or 0
    p2 = card.get("effectParam2") or 0
    table = {
        "none": 0,
        "on_enter_draw": p1 * 650,
        "on_death_draw": p1 * 500,
        "activated_draw_for_energy": 550,
        "on_enter_freeze_and_draw_ability": 1000,
        "on_enter_freeze_enemy": p1 * 550,
        "on_combat_freeze": p1 * 600,
        "on_enter_damage_enemy": p1 * 1.0,
        "on_death_damage_attacker": p1 * 0.7,
        "on_enter_buff_allies": p1 * 1.5,
        "aura_per_ally_atk": p1 * 1.4,
        "aura_per_free_energy_atk": p1 * 2.0,
        "aura_damage_reduction": p1 * 2.2,
        "on_enter_heal_player": p1 * 0.6,
        "on_death_heal_player": p1 * 0.5,
        "on_turn_end_heal_ally": p1 * 1.2,
        "on_turn_end_burn_opponent": p1 * 1.3,
        "on_attach_energy_buff_atk": p1 * 1.0,
        "bonus_vs_energized": p1 * 0.8,
        "stealth_if_attached": 300,
        "on_enter_attach_free_energy": p1 * 300,
        "on_enter_gain_free_energy": p1 * 750,
        "on_enter_revive_base": 750,
        "on_enter_heal_and_shield": p1 * 0.6 + 650,
        "on_attack_area_damage": p1 * 1.8 - p2 * 200,
        "double_element_energy": p1 * 1.8,
        "on_kill_steal_free_energy": p1 * 700,
    }
    return int(round(table.get(eff, 0)))


def main() -> int:
    default_cards = os.path.join(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
        "assets", "loft", "tcg", "set01", "cards.json",
    )
    parser = argparse.ArgumentParser(description="Audit PSBox TCG creature power balance by rarity.")
    parser.add_argument("cards_json", nargs="?", default=default_cards, help="Path to cards.json")
    parser.add_argument("--threshold", type=int, default=OUTLIER_THRESHOLD, help="Outlier delta threshold")
    args = parser.parse_args()

    with open(args.cards_json, "r", encoding="utf-8") as f:
        data = json.load(f)
    cards = [c for c in (data if isinstance(data, list) else data["cards"]) if c.get("kind") == "creature"]

    by_rarity = defaultdict(list)
    by_element = defaultdict(list)
    for c in cards:
        body = c["atk"] + c["hp"]
        kw = sum(KW_VALUES.get(k, 0) for k in (c.get("keywords") or []))
        eff = effect_value(c)
        total = body + kw + eff
        net = total - c["cost"] * COST_STEP
        row = (net, total, body, kw, eff, c)
        by_rarity[c["rarity"]].append(row)
        by_element[c["element"]].append(row)

    outliers = 0
    for rar in ["common", "uncommon", "rare", "epic", "legendary"]:
        rows = sorted(by_rarity[rar], key=lambda x: -x[0])
        if not rows:
            continue
        avg_tot = sum(r[1] for r in rows) / len(rows)
        avg_net = sum(r[0] for r in rows) / len(rows)
        print(f"\n=== {rar.upper()} ({len(rows)} cartas) | Média Poder={avg_tot:.0f} | Média Líq(custo)={avg_net:.0f} ===")
        for net, tot, body, kw, eff, c in rows:
            delta = net - avg_net
            flag = ""
            if delta > args.threshold:
                flag = "  <-- ACIMA"
                outliers += 1
            elif delta < -args.threshold:
                flag = "  <-- ABAIXO"
                outliers += 1
            print(
                f"  {c['id']} | {c['element']:6s} | c={c['cost']} | {c['atk']:4d}/{c['hp']:4d} | "
                f"kw={kw:3d} eff={eff:4d} | Tot={tot:4d} | Líq={net:4d} ({delta:+5.0f}) | {c['name']}{flag}"
            )

    print("\n=== MÉDIA POR ELEMENTO (todas as 12 criaturas) ===")
    for el in ["fire", "frost", "nature", "light", "shadow"]:
        rows = by_element[el]
        avg_tot = sum(r[1] for r in rows) / len(rows)
        avg_net = sum(r[0] for r in rows) / len(rows)
        print(f"  {el:6s}: Média Poder={avg_tot:.0f} | Média Líq(custo)={avg_net:.0f}")

    print(f"\nTotal de outliers (|delta| > {args.threshold}): {outliers}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
