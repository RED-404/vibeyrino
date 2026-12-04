// SPDX-FileCopyrightText: 2025 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "util/IncognitoBrowser.hpp"

#include "Test.hpp"

using namespace chatterino;

TEST(IncognitoBrowser, getPrivateSwitch)
{
    using namespace chatterino::incognitobrowser::detail;

    ASSERT_EQ(getPrivateSwitch("firefox.exe"), "-private-window");
    ASSERT_EQ(getPrivateSwitch("firefox"), "-private-window");
    ASSERT_EQ(getPrivateSwitch("firefox-forsen-version"), "-private-window");
    ASSERT_EQ(getPrivateSwitch("zen.exe"), "-private-window");
    ASSERT_EQ(getPrivateSwitch("zen-bin"), "-private-window");
    ASSERT_EQ(getPrivateSwitch("zen-desktop"), "-private-window");
    ASSERT_EQ(getPrivateSwitch("zen-twilight"), "-private-window");

    ASSERT_EQ(getPrivateSwitch("chrome.exe"), "-incognito");
    ASSERT_EQ(getPrivateSwitch("google-chrome-stable"), "-incognito");
    ASSERT_EQ(getPrivateSwitch("Google Chrome"), "-incognito");

    ASSERT_EQ(getPrivateSwitch("opera.exe"), "-incognito");
    ASSERT_EQ(getPrivateSwitch("vivaldi"), "-incognito");
    ASSERT_EQ(getPrivateSwitch("vivaldi-snapshot"), "-incognito");
    ASSERT_EQ(getPrivateSwitch("vivaldi-stable"), "-incognito");

    ASSERT_EQ(getPrivateSwitch("msedge.exe"), "-inprivate");
    ASSERT_EQ(getPrivateSwitch("Microsoft Edge"), "-inprivate");

    ASSERT_EQ(getPrivateSwitch("omarchy-launch-browser"), "--private");
    ASSERT_EQ(getPrivateSwitch("/usr/bin/omarchy-launch-browser"), "--private");
    ASSERT_EQ(getPrivateSwitch("/opt/ladybird/bin/ladybird"),
              "--temporary-profile");

    ASSERT_EQ(getPrivateSwitch("unsupportedBrowser.exe"), "");
}
