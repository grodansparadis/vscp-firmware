#include "profiles.h"

#define FOUR_1K_PAGES(n) { (n), 1024 }, { (n) + 1, 1024 }, \
                        { (n) + 2, 1024 }, { (n) + 3, 1024 }

static const stm32_rom_erase_unit_t f103_pages[] = {
    FOUR_1K_PAGES(0), FOUR_1K_PAGES(4), FOUR_1K_PAGES(8), FOUR_1K_PAGES(12),
    FOUR_1K_PAGES(16), FOUR_1K_PAGES(20), FOUR_1K_PAGES(24), FOUR_1K_PAGES(28),
    FOUR_1K_PAGES(32), FOUR_1K_PAGES(36), FOUR_1K_PAGES(40), FOUR_1K_PAGES(44),
    FOUR_1K_PAGES(48), FOUR_1K_PAGES(52), FOUR_1K_PAGES(56), FOUR_1K_PAGES(60)
};

static const stm32_rom_erase_unit_t f401_sectors[] = {
    {0, 16u * 1024u}, {1, 16u * 1024u}, {2, 16u * 1024u}, {3, 16u * 1024u},
    {4, 64u * 1024u}, {5, 128u * 1024u}, {6, 128u * 1024u}, {7, 128u * 1024u}
};

const stm32_rom_profile_t stm32_rom_f103c8 = {
    0x0410, 0x08000000u, f103_pages, sizeof f103_pages / sizeof f103_pages[0]
};

const stm32_rom_profile_t stm32_rom_f401re = {
    0x0433, 0x08000000u, f401_sectors, sizeof f401_sectors / sizeof f401_sectors[0]
};
