#pragma once
// The case: copper that ages with MIX. 0 = polished, 100 = dark bronze with verdigris creeping in from the edges and
// running down below every seam. Rubbing it with the mouse polishes it for a while.
#include <cstdint>
#include <vector>
#include "gui/pixel_gui.h"

namespace pat {

class Metal {
public:
    static constexpr int W = 400, H = 270;
    static constexpr int kAges = 64;
    void build();                               // once: works out where the patina will grow
    bool ready() const { return !px_.empty(); }
    void setAge(int age);                       // 0..kAges
    int age() const { return age_; }
    void rub(int x0, int y0, int x1, int y1);   // the mouse went from here to there
    void step();                                // once per frame: what was rubbed goes dull again
    unsigned version() const { return ver_; }   // changes with the picture
    const std::vector<uint32_t>& picture();     // W x H, brought up to date
    static uint32_t brass(uint32_t clean, int band, int x, int y, float age); // a knob cap of the same metal

private:
    std::vector<uint32_t> px_;
    std::vector<uint8_t> from_, grain_, rub_;   // age at which the pixel turns green, texture, rubbed
    std::vector<int8_t> sheen_;
    std::vector<uint32_t> lut_;                 // colour by brightness, depth of the patina and grain, for lutAge_
    int lutAge_ = -1;
    int age_ = kAges;
    unsigned ver_ = 1;
    unsigned tick_ = 0;
    int d0x_ = 0, d0y_ = 0, d1x_ = W - 1, d1y_ = H - 1; // needs a repaint
    int r0x_ = W, r0y_ = H, r1x_ = -1, r1y_ = -1;       // rubbed area
    void dirty(int x0, int y0, int x1, int y1);
};

} // namespace pat
