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
