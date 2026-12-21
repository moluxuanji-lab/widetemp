// SPDX-License-Identifier: GPL-3.0-or-later
/* Exercise the board guard without issuing a real reset. */
#include <assert.h>
#include <setjmp.h>
#include <stdbool.h>

enum { PVD_IRQn = 1, PWR_CSR_PVDO = 4, PWR_PVDLEVEL_6 = 0xC0,
       PWR_PVD_MODE_IT_RISING = 0x10001 };
typedef struct { unsigned PVDLevel, Mode; } PWR_PVDTypeDef;
static struct { unsigned CSR; } power;
#define PWR (&power)

static bool clock_on, configured, armed, enabled, pending, masked;
static unsigned priority;
static jmp_buf reset;

static void __HAL_RCC_PWR_CLK_ENABLE(void) { clock_on = true; }
static void HAL_NVIC_DisableIRQ(int irq) { assert(irq == PVD_IRQn); enabled = false; }
static void HAL_PWR_ConfigPVD(PWR_PVDTypeDef *p)
{
    assert(clock_on && !enabled);
    assert(p->PVDLevel == PWR_PVDLEVEL_6 && p->Mode == PWR_PVD_MODE_IT_RISING);
    configured = true;
}
static void __HAL_PWR_PVD_EXTI_CLEAR_FLAG(void) { pending = false; }
static void HAL_NVIC_ClearPendingIRQ(int irq) { assert(irq == PVD_IRQn); }
static void HAL_NVIC_SetPriority(int irq, unsigned pre, unsigned sub)
{
    assert(irq == PVD_IRQn && sub == 0);
    priority = pre;
}
static void HAL_PWR_EnablePVD(void) { armed = true; }
static void rt_hw_us_delay(unsigned us) { assert(armed && us > 0); }
static void HAL_NVIC_EnableIRQ(int irq)
{
    assert(irq == PVD_IRQn && armed && priority == 0);
    enabled = true;
}
static void __disable_irq(void) { masked = true; }
static void NVIC_SystemReset(void) { longjmp(reset, 1); }

#include "pvd.inc"

int main(void)
{
    enabled = pending = true;
    priority = 15;
    if (setjmp(reset) != 0)
        return 1;  /* Healthy startup must not reset. */
    sram_arm_voltage_reset();
    assert(configured && enabled && !pending && armed && !masked);

    /* A short dip may already have ended by the time the IRQ runs. */
    if (setjmp(reset) == 0) {
        PVD_IRQHandler();
        return 2;
    }
    assert(masked);

    /* No new edge is guaranteed if VDD is already low at startup. */
    masked = armed = false;
    power.CSR = PWR_CSR_PVDO;
    if (setjmp(reset) == 0) {
        sram_arm_voltage_reset();
        return 3;
    }
    return 0;
}
