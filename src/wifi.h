/* Keeps an eye on the console's Wi-Fi: other parts wait for it to return, and the log shows what was going on. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "os.h"

/** Call every frame */
void WifiUpdate(const Controls *controls);

bool WifiIsUp(void);

/** In percent, or -1 if unknown */
int WifiSignal(void);

/** How often it has come back since the app started. Connections from before that are of no use any more. */
unsigned WifiReturns(void);
