#pragma once
// Procedural pixel robots: a 12x12 sprite generated from a hash of the agent's name, so the same
// worktree always gets the same robot. Port of the generator in the "Agent Deck Robots" browser
// playground. Keep the two in sync: same name, same robot, in both.
#include <stdint.h>

#define ROBOT_N 12

enum RobotState { R_NEED, R_WORK, R_IDLE, R_DONE };

struct RobotEye { int8_t x0, y, h, look; uint32_t lids[3]; };

struct Robot {
  uint32_t g[ROBOT_N][ROBOT_N];  // 0xRRGGBB, 0 = empty
  RobotEye eyes[8];
  int n_eyes;
  int ly0;         // first leg row (walking only moves rows below it)
  uint32_t phase;  // per-robot time offset so they don't all move in sync
};

struct RobotFrame {
  uint32_t g[ROBOT_N][ROBOT_N];
  uint32_t frame;  // changes 4x per second: redraw only when it does
  int hop;         // px above the resting position
};

void robot_generate(Robot &r, const char *name);
void robot_frame(const Robot &r, RobotState st, uint32_t t_ms, RobotFrame &out);
