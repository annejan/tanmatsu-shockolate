// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// USB mouse (and keyboard) on the Tanmatsu's USB-C host port.
#pragma once

/// Start the USB host a few seconds from now, and feed mouse movement to the game.
void usb_mouse_start(void);
