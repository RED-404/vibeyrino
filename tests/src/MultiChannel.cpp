// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "util/MultiChannel.hpp"

#include "Test.hpp"

using namespace chatterino;

TEST(MultiChannel, SpecsMatchYouTubeHandleWithOrWithoutAt)
{
    const MultiChannel::Spec channel{
        .platform = MultiChannel::Platform::YouTube,
        .name = "Anniepants",
    };
    const MultiChannel::Spec handle{
        .platform = MultiChannel::Platform::YouTube,
        .name = "@Anniepants",
    };

    EXPECT_TRUE(channel.matches(handle));
}

TEST(MultiChannel, SpecsRequireSamePlatform)
{
    const MultiChannel::Spec youtube{
        .platform = MultiChannel::Platform::YouTube,
        .name = "@Anniepants",
    };
    const MultiChannel::Spec twitch{
        .platform = MultiChannel::Platform::Twitch,
        .name = "Anniepants",
    };

    EXPECT_FALSE(youtube.matches(twitch));
}

TEST(MultiChannel, ResolvePriorityPreservesMultipleSamePlatformChannels)
{
    const std::vector<MultiChannel::Spec> channels{
        {.platform = MultiChannel::Platform::Twitch, .name = "twitch_a"},
        {.platform = MultiChannel::Platform::YouTube, .name = "@yt_chan"},
        {.platform = MultiChannel::Platform::Twitch, .name = "twitch_b"},
        {.platform = MultiChannel::Platform::Kick, .name = "kick_chan"},
    };

    const auto ordered = MultiChannel::resolveStreamlinkPriority(
        channels, {}, QStringLiteral("Kick\nYouTube\nTwitch"));

    ASSERT_EQ(ordered.size(), 4U);
    EXPECT_EQ(ordered[0].name, "kick_chan");
    EXPECT_EQ(ordered[1].name, "@yt_chan");
    EXPECT_EQ(ordered[2].name, "twitch_a");
    EXPECT_EQ(ordered[3].name, "twitch_b");
}

TEST(MultiChannel, ResolveExplicitPriorityNormalizesAtAndAppendsMissing)
{
    const std::vector<MultiChannel::Spec> channels{
        {.platform = MultiChannel::Platform::Twitch, .name = "twitch_a"},
        {.platform = MultiChannel::Platform::YouTube, .name = "Anniepants"},
        {.platform = MultiChannel::Platform::Kick, .name = "kick_chan"},
    };
    const std::vector<MultiChannel::Spec> explicitPriority{
        {.platform = MultiChannel::Platform::YouTube, .name = "@Anniepants"},
        {.platform = MultiChannel::Platform::YouTube, .name = "Anniepants"},
    };

    const auto ordered = MultiChannel::resolveStreamlinkPriority(
        channels, explicitPriority, QStringLiteral("Kick\nYouTube\nTwitch"));

    ASSERT_EQ(ordered.size(), 3U);
    EXPECT_EQ(ordered[0].platform, MultiChannel::Platform::YouTube);
    EXPECT_EQ(ordered[0].name, "Anniepants");
    EXPECT_EQ(ordered[1].name, "twitch_a");
    EXPECT_EQ(ordered[2].name, "kick_chan");
}
