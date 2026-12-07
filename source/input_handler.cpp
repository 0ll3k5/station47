#include "input_handler.hpp"

namespace xmb {

void InputHandler::Init() {
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad_);
    hidInitializeTouchScreen();
}

InputState InputHandler::Poll(float dtSeconds) {
    padUpdate(&pad_);
    u64 kDown = padGetButtonsDown(&pad_);
    u64 kHeld = padGetButtons(&pad_);
    HidAnalogStickState stick = padGetStickPos(&pad_, 0);

    HidTouchScreenState touchState{};
    hidGetTouchScreenStates(&touchState, 1);
    bool isTouched = (touchState.count > 0);

    InputState out;
    out.confirm      = (kDown & HidNpadButton_A) != 0;
    out.back         = (kDown & HidNpadButton_B) != 0;
    out.favorite     = (kDown & HidNpadButton_X) != 0;
    out.search       = (kDown & HidNpadButton_Y) != 0;
    out.clkModal     = (kDown & HidNpadButton_L) != 0;
    out.tabNext      = (kDown & HidNpadButton_R) != 0;
    out.aiModal      = (kDown & HidNpadButton_ZL) != 0;
    out.jksvModal    = (kDown & HidNpadButton_ZR) != 0;
    out.toggleSelect = (kDown & HidNpadButton_Minus) != 0;
    out.cycleSort    = (kDown & HidNpadButton_StickR) != 0;
    out.systemTab    = (kDown & HidNpadButton_Plus) != 0;
    out.touchTap     = (isTouched && !wasTouched_);
    if (isTouched) {
        out.touchX = static_cast<int>(touchState.touches[0].x);
        out.touchY = static_cast<int>(touchState.touches[0].y);
    }
    wasTouched_ = isTouched;

    constexpr s32 kDeadzone = 12000;
    int dirX = 0;
    if ((kHeld & HidNpadButton_Left) || stick.x < -kDeadzone)  dirX = -1;
    if ((kHeld & HidNpadButton_Right) || stick.x > kDeadzone)  dirX = 1;

    int dirY = 0;
    if ((kHeld & HidNpadButton_Up) || stick.y > kDeadzone)     dirY = -1;
    if ((kHeld & HidNpadButton_Down) || stick.y < -kDeadzone)  dirY = 1;

    if (dirX != 0) {
        if (dirX != lastDirX_ || (kDown & (HidNpadButton_Left | HidNpadButton_Right))) {
            out.left  = (dirX < 0);
            out.right = (dirX > 0);
            holdTimerX_ = 0.34f;
        } else {
            holdTimerX_ -= dtSeconds;
            if (holdTimerX_ <= 0.0f) {
                out.left  = (dirX < 0);
                out.right = (dirX > 0);
                holdTimerX_ = 0.14f;
            }
        }
    } else {
        holdTimerX_ = 0.0f;
    }
    lastDirX_ = dirX;

    if (dirY != 0) {
        if (dirY != lastDirY_ || (kDown & (HidNpadButton_Up | HidNpadButton_Down))) {
            out.up   = (dirY < 0);
            out.down = (dirY > 0);
            holdTimerY_ = 0.32f;
        } else {
            holdTimerY_ -= dtSeconds;
            if (holdTimerY_ <= 0.0f) {
                out.up   = (dirY < 0);
                out.down = (dirY > 0);
                holdTimerY_ = 0.11f;
            }
        }
    } else {
        holdTimerY_ = 0.0f;
    }
    lastDirY_ = dirY;

    return out;
}

} // namespace xmb
