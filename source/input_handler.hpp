#pragma once

#include <switch.h>

namespace xmb {

struct InputState {
    bool left = false;
    bool right = false;
    bool up = false;
    bool down = false;
    bool confirm = false;      // A
    bool back = false;         // B
    bool favorite = false;     // X
    bool search = false;       // Y
    bool clkModal = false;     // L
    bool tabNext = false;      // R
    bool aiModal = false;      // ZL
    bool jksvModal = false;    // ZR
    bool toggleSelect = false; // - (Minus)
    bool cycleSort = false;    // StickR
    bool systemTab = false;    // + (Plus)
    bool touchTap = false;
    int touchX = 0;
    int touchY = 0;
};

class InputHandler {
public:
    void Init();
    InputState Poll(float dtSeconds);

private:
    PadState pad_{};
    float holdTimerX_ = 0.0f;
    float holdTimerY_ = 0.0f;
    int lastDirX_ = 0;
    int lastDirY_ = 0;
    bool wasTouched_ = false;
};

} // namespace xmb
