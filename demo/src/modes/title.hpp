#pragma once
#include <pnes/extras/ui/text.hpp>

namespace title {
    void main();

    void nmi_handler();
    void irq_handler();

    void InitTitleScreen();

    enum titleOptions : u8 {
        NewGame = 0,
        Continue = 1,
        Options  = 2,
        About    = 3,   // scrolls to an empty page; B returns
#if defined(TARGET_MACOS) || defined(TARGET_WINDOWS) || defined(TARGET_LINUX) || defined(TARGET_ANDROID)
        Quit     = 4,
        End      = Quit
#else
        End      = About
#endif
    };
}
