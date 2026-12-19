// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <optional>
#include <vector>

namespace xc::json { class Value; }

namespace xc::loft::arcade {

inline constexpr int kWidth = 320;
inline constexpr int kHeight = 240;
inline constexpr int kTicksPerSecond = 60;

struct Point {
    int x;
    int y;
};

struct Wave {
    int columns;
    int rows;
    int moveEveryTicks;
    int fireEveryTicks;
    int pointsPerEnemy;
};

class Definition {
public:
    static std::optional<Definition> parse(const json::Value& value);
    const std::vector<Wave>& waves() const { return waves_; }
    int lives() const { return lives_; }

private:
    Definition() = default;
    int lives_ = 0;
    std::vector<Wave> waves_;
};

struct Input {
    bool left = false;
    bool right = false;
    bool fire = false;
};

struct Shot {
    Point position;
    bool enemy;
};

enum class Result { Playing, Won, Lost };

class Game {
public:
    explicit Game(const Definition& definition);
    void step(Input input);

    Point player() const { return player_; }
    const std::vector<Point>& enemies() const { return enemies_; }
    const std::vector<Shot>& shots() const { return shots_; }
    int lives() const { return lives_; }
    int score() const { return score_; }
    Result result() const { return result_; }

private:
    void startWave();
    void updateEnemies();
    void updateShots();

    Definition definition_;
    std::size_t wave_ = 0;
    Point player_{kWidth / 2, kHeight - 16};
    std::vector<Point> enemies_;
    std::vector<Shot> shots_;
    int lives_;
    int score_ = 0;
    int direction_ = 1;
    int moveTimer_ = 0;
    int enemyFireTimer_ = 0;
    int playerFireTimer_ = 0;
    int protectionTicks_ = 0;
    Result result_ = Result::Playing;
};

} // namespace xc::loft::arcade
