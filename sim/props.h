// SPDX-License-Identifier: GPL-2.0-only
// The quad's two front propellers as its own camera sees them: in the picture's bottom corners, about where fpvNOW's HUD has its
// panels. Smeared by the shutter: blades at idle, a disc at full throttle.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sim {

class Props {
public:
  Props(int width, int height); // of the picture: 4:3, whatever its pixels
  // On by dt seconds. throttle: 0 (armed, idle) .. 1; under 0: they stop
  void step(double dt, float throttle);
  void draw(uint8_t *rgba) const; // over the picture (width x height x 4 bytes)
  double speed() const { return _speed; } // turns a second

private:
  struct Spot { // a pixel with some of a propeller in it
    uint32_t at;   // its number
    uint8_t which; // left, right
    float angle, half; // where it is on the disc; half a blade's width there (both in turns)
    float edge;    // how much of it is on the disc at all
    float tip;     // 0 .. 1: the blades' ends are of another colour
    float solid;   // the motor's bell and the arm: always there, 0 .. 1, and its brightness
    float shade;
  };
  std::vector<Spot> _spots;
  double _speed = 0, _swept = 0;
  std::array<double, 2> _turn{0.1, 0.27}; // where each is, in turns
};

} // namespace sim
