/* The settings and button screens. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

void MenusOpen(void);
/** @return false once the player leaves, with everything saved */
bool MenusUpdate(uint32_t pressed);
void MenusDraw(void);
