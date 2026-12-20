// SPDX-License-Identifier: GPL-3.0-or-later
#include "loft/minigames/arcade/arcade_game.h"
#include "util/json.h"

#include <algorithm>
#include <cmath>

namespace xc::loft::arcade {
namespace {

int readInt(const json::Value& value, int minimum, int maximum) {
    if (!value.isNumber()) return 0;
    const double number = value.asNumber();
    if (!(number >= minimum && number <= maximum) || std::trunc(number) != number) return 0;
    return static_cast<int>(number);
}

bool hit(Point target, Point shot, int previousY) {
    return std::abs(target.x - shot.x) <= 7 &&
           std::min(previousY, shot.y) <= target.y + 5 &&
           std::max(previousY, shot.y) >= target.y - 5;
}

} // namespace

std::optional<Definition> Definition::parse(const json::Value& value) {
    if (!value.isObject() || readInt(value["version"], 1, 1) != 1) return std::nullopt;
    Definition definition;
    definition.lives_ = readInt(value["lives"], 1, 9);
    const auto& waves = value["waves"];
    if (!definition.lives_ || !waves.isArray() || waves.items().empty() || waves.items().size() > 32)
        return std::nullopt;
    for (const auto& row : waves.items()) {
        Wave wave{readInt(row["columns"], 1, 12), readInt(row["rows"], 1, 6),
                  readInt(row["moveEveryTicks"], 1, 120), readInt(row["fireEveryTicks"], 15, 600),
                  readInt(row["pointsPerEnemy"], 1, 1000)};
        if (!row.isObject() || !wave.columns || !wave.rows || !wave.moveEveryTicks ||
            !wave.fireEveryTicks || !wave.pointsPerEnemy) return std::nullopt;
        definition.waves_.push_back(wave);
    }
    return definition;
}

Game::Game(const Definition& definition)
    : definition_(definition), lives_(definition_.lives()) {
    startWave();
}

void Game::startWave() {
    const auto& wave = definition_.waves()[wave_];
    enemies_.clear();
    shots_.clear();
    direction_ = 1;
    moveTimer_ = wave.moveEveryTicks;
    enemyFireTimer_ = wave.fireEveryTicks;
    const int startX = (kWidth - (wave.columns - 1) * 20) / 2;
    for (int row = 0; row < wave.rows; ++row) {
        for (int column = 0; column < wave.columns; ++column)
            enemies_.push_back({startX + column * 20, 24 + row * 16});
    }
}

void Game::updateEnemies() {
    const auto& wave = definition_.waves()[wave_];
    if (--moveTimer_ == 0) {
        moveTimer_ = wave.moveEveryTicks;
        const int shift = direction_ * 4;
        const bool atEdge = std::any_of(enemies_.begin(), enemies_.end(), [shift](Point p) {
            return p.x + shift < 8 || p.x + shift >= kWidth - 8;
        });
        if (atEdge) direction_ = -direction_;
        for (auto& enemy : enemies_) {
            if (atEdge) enemy.y += 10;
            else enemy.x += shift;
            if (enemy.y >= player_.y - 10) result_ = Result::Lost;
        }
    }
    if (--enemyFireTimer_ == 0) {
        enemyFireTimer_ = wave.fireEveryTicks;
        const auto shooter = std::min_element(enemies_.begin(), enemies_.end(), [this](Point a, Point b) {
            const int da = std::abs(a.x - player_.x);
            const int db = std::abs(b.x - player_.x);
            return da == db ? a.y > b.y : da < db;
        });
        shots_.push_back({*shooter, true});
    }
}

void Game::updateShots() {
    auto active = shots_.begin();
    for (Shot shot : shots_) {
        const int previousY = shot.position.y;
        shot.position.y += shot.enemy ? 3 : -5;
        if (shot.position.y < 0 || shot.position.y >= kHeight) continue;
        if (shot.enemy) {
            if (hit(player_, shot.position, previousY)) {
                if (protectionTicks_ == 0) {
                    if (--lives_ == 0) result_ = Result::Lost;
                    protectionTicks_ = kTicksPerSecond;
                }
                continue;
            }
        } else {
            // Resolve against the lowest enemy crossed by this upward-moving shot.
            auto target = enemies_.end();
            for (auto enemy = enemies_.begin(); enemy != enemies_.end(); ++enemy) {
                if (hit(*enemy, shot.position, previousY) &&
                    (target == enemies_.end() || enemy->y > target->y)) target = enemy;
            }
            if (target != enemies_.end()) {
                enemies_.erase(target);
                score_ += definition_.waves()[wave_].pointsPerEnemy;
                continue;
            }
        }
        *active++ = shot;
    }
    shots_.erase(active, shots_.end());
}

void Game::step(Input input) {
    if (result_ != Result::Playing) return;
    player_.x = std::clamp(player_.x + 3 * (int(input.right) - int(input.left)), 8, kWidth - 9);
    if (protectionTicks_ > 0) --protectionTicks_;
    if (playerFireTimer_ > 0) --playerFireTimer_;
    if (input.fire && playerFireTimer_ == 0) {
        shots_.push_back({{player_.x, player_.y - 8}, false});
        playerFireTimer_ = 12;
    }
    updateEnemies();
    if (result_ != Result::Playing) return;
    updateShots();
    if (result_ == Result::Playing && enemies_.empty()) {
        if (++wave_ == definition_.waves().size()) result_ = Result::Won;
        else startWave();
    }
}

} // namespace xc::loft::arcade
