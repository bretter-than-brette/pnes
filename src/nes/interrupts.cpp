#include <pnes/interrupts.hpp>
#include <pnes/technology.hpp>

namespace irq {

volatile bool nmi_done;

void reset() {
    JUMP_INDIRECT($fffc);
}

} // namespace irq
