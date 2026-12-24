// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
// How ApplicationHost shows the online sign-in page where the platform offers
// something that returns to the game by itself (docs/multiplayer/client.md).
namespace GAGCore::SignInPage
{
// Opens the page and returns true, or returns false to use the plain browser.
// Apple: an ASWebAuthenticationSession. Android: a Custom Tab over the game.
bool open(const std::string &url);
#ifdef __APPLE__
// Closes the session's window if it is still open. Main thread only.
void close();
#endif
} // namespace GAGCore::SignInPage
