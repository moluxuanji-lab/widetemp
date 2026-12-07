/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef WIDETEMP_RESET_ORIGIN_H
#define WIDETEMP_RESET_ORIGIN_H

#include <stdint.h>

#define WIDETEMP_RESET_FROM_BUTTON 1u
#define WIDETEMP_RESET_FROM_HOST 2u
#define WIDETEMP_RESET_FROM_CCU 3u
#define WIDETEMP_RESET_APP_PENDING UINT32_C(0x57545000)
#define WIDETEMP_RESET_BOOT_HANDOFF UINT32_C(0x57520000)

/* RCC_CSR flags are shifted down by 24; reserve exact software reset or
 * software + pin (the reset pin can reflect an internally generated reset).
 * Never override a competing watchdog, power, or low-power flag. */
static inline uint16_t widetemp_reset_origin(uint16_t flags, uint32_t stage,
                                             uint32_t token, uint32_t check)
{
    uint32_t source = token & UINT32_C(0xff);
    if ((flags != 0x10u && flags != 0x14u) ||
        (token & UINT32_C(0xffffff00)) != stage || check != ~token ||
        source < WIDETEMP_RESET_FROM_BUTTON || source > WIDETEMP_RESET_FROM_CCU)
        return 0;
    return (uint16_t)source;
}

/* The handoff stage carries the full shifted RCC reset snapshot, including
 * ambiguous combinations. A nonzero direct application sample always wins:
 * the standard HAL clock deinit clears these flags on a normal QBoot jump. */
static inline uint32_t widetemp_boot_handoff_token(uint16_t flags, uint16_t origin)
{
    return WIDETEMP_RESET_BOOT_HANDOFF | ((uint32_t)flags << 8) | origin;
}

static inline uint16_t widetemp_decode_boot_handoff(uint16_t direct,
                                                  uint32_t token, uint32_t check,
                                                  int consumed, uint16_t *origin)
{
    uint16_t flags = (uint16_t)((token >> 8) & 0xffu);
    uint16_t source = (uint16_t)(token & 0xffu);
    *origin = 0;
    if (direct || !consumed || check != ~token ||
        (token & UINT32_C(0xffff0000)) != WIDETEMP_RESET_BOOT_HANDOFF ||
        (flags & 1u) || source > WIDETEMP_RESET_FROM_CCU)
        return direct;
    if (flags == 0x10u || flags == 0x14u)
        *origin = source;
    return flags;
}

#if defined(STM32F407xx) && defined(WIDETEMP_RESET_ORIGIN_HW)
/* BKP18R/BKP19R are reserved for this handoff in both images. These are
 * not the RTC driver calendar slots. Preserve PWREN/DBP and the RTC clock. */
static inline int widetemp_reset_token_write(uint32_t token)
{
    uint32_t pwr_clock = RCC->APB1ENR & RCC_APB1ENR_PWREN;
    __HAL_RCC_PWR_CLK_ENABLE();
    uint32_t dbp = PWR->CR & PWR_CR_DBP;
    PWR->CR |= PWR_CR_DBP;
    /* Give the APB write protection change time to reach the backup domain.
     * No SysTick dependency: this runs before HAL init and at app jump. */
    for (unsigned i = 0; i < 32u; ++i)
        (void)PWR->CR;

    /* Invalidate first; a reset between writes cannot make an older token
     * valid at the new stage. Store a complement to reject partial writes. */
    RTC->BKP19R = 0;
    RTC->BKP18R = token;
    if (token)
        RTC->BKP19R = ~token;
    int ok = RTC->BKP18R == token && RTC->BKP19R == (token ? ~token : 0u);
    if (!dbp)
        PWR->CR &= ~PWR_CR_DBP;
    if (!pwr_clock)
        __HAL_RCC_PWR_CLK_DISABLE();
    return ok;
}

static inline int widetemp_reset_token_take(uint32_t *token, uint32_t *check)
{
    *token = RTC->BKP18R;
    *check = RTC->BKP19R;
    return (*token == 0u && *check == 0u) || widetemp_reset_token_write(0u);
}
#endif

#endif
