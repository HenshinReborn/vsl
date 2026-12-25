/* Controls during a stream: from the Vita's buttons and touch pads to the computer's input. */
#pragma once

#include <stdbool.h>

#include <ihslib.h>

#include "os.h"

void PlayBegin(void);
/** Call every frame. @return true once the player asked to quit, by holding L + R + Start or from the menu */
bool PlayUpdate(IHS_Session *session, const Controls *controls);
/** Draws the menu that a short press of L + R + Start opens, if it is open */
void PlayDrawMenu(void);
void PlayEnd(void);
