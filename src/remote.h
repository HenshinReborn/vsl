#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <vita2d.h>

/*
 * Streaming from outside the home network. The app joins the user's own Tailscale network by
 * itself, and hosts are searched for on every device there as well as on the local Wi-Fi.
 */

/** Joins right away if it was left switched on. Call once the network is up. */
void RemoteInit(void);

/** Call every frame; (re)starts the connection when needed. */
void RemoteUpdate(void);

/** Connects anew, for when nothing gets through any more. Does nothing if it is switched off. */
void RemoteRestart(void);

/** Leaves the network when the app ends. The choice stays remembered. */
void RemoteStop(void);

bool RemoteEnabled(void);

/** Switches it on or off and remembers the choice. */
void RemoteToggle(void);

/** True while the user has to sign in with a QR code */
bool RemoteNeedsLogin(void);

/** One line about the connection. @return true if it reports a problem */
bool RemoteStatusText(char *text, size_t size);

void RemoteDrawLogin(vita2d_pgf *font);

/** Whether this address belongs to the Tailscale network */
bool RemoteIsAddress(const uint8_t ip[4]);
