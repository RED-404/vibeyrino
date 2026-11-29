#include "util/MultiChannel.hpp"

#include "Application.hpp"
#include "common/WindowDescriptors.hpp"
#include "messages/Message.hpp"
#include "providers/kick/KickChatServer.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "providers/youtube/YouTubeChatServer.hpp"
#include "singletons/Settings.hpp"
#include "util/QCompareTransparent.hpp"
#include "util/QMagicEnum.hpp"

#include <QUuid>
#include <QVarLengthArray>

#include <algorithm>
#include <set>

namespace {

using namespace chatterino;
using namespace Qt::Literals;

QString makeChannelName(const std::set<QString, QCompareCaseInsensitive> &known,
                        bool space)
{
    if (known.empty())
    {
        return u"Multichannel[empty]"_s;
    }

    bool first = true;
    QString combined;
    for (const auto &name : known)
    {
        if (first)
        {
            first = false;
        }
        else
        {
            combined += u',';
            if (space)
            {
                combined += u' ';
            }
        }
        combined += name;
    }
    return combined;
}

QString makeChannelName(std::span<const MultiChannel::Spec> specs, bool space)
{
    std::set<QString, QCompareCaseInsensitive> known;
    for (const auto &spec : specs)
    {
        known.emplace(spec.name);
    }
    return makeChannelName(known, space);
}

QString makeChannelName(std::span<const MultiChannel::ChildChannel> specs,
                        bool space)
{
    std::set<QString, QCompareCaseInsensitive> known;
    for (const auto &spec : specs)
    {
        known.emplace(spec.channel->getName());
    }
    return makeChannelName(known, space);
}

ChannelPtr resolveChannel(const MultiChannel::Spec &spec)
{
    switch (spec.platform)
    {
        case MultiChannel::Platform::Twitch:
            return getApp()->getTwitch()->getOrAddChannel(spec.name);
        case MultiChannel::Platform::Kick:
            return getApp()->getKickChatServer()->getOrCreate(spec.name);
        case MultiChannel::Platform::YouTube:
            return getApp()->getYouTubeChatServer()->getOrCreate(spec.name);
    }
    return Channel::getEmpty();
}

}  // namespace

namespace chatterino {

bool MultiChannel::Spec::matches(const Spec &other) const
{
    if (this->platform != other.platform)
    {
        return false;
    }

    auto lhs = this->name.trimmed();
    auto rhs = other.name.trimmed();
    if (this->platform == Platform::YouTube)
    {
        if (lhs.startsWith(u'@'))
        {
            lhs.remove(0, 1);
        }
        if (rhs.startsWith(u'@'))
        {
            rhs.remove(0, 1);
        }
    }
    return lhs.compare(rhs, Qt::CaseInsensitive) == 0;
}

ChildChannelDescriptor MultiChannel::Spec::descriptor() const
{
    return ChildChannelDescriptor{
        .platform = qmagicenum::enumNameString(this->platform),
        .channelName = this->name,
    };
}

std::optional<MultiChannel::Spec> MultiChannel::Spec::fromDescriptor(
    const ChildChannelDescriptor &descriptor)
{
    auto platform = qmagicenum::enumCast<Platform>(descriptor.platform);
    if (!platform)
    {
        return std::nullopt;
    }
    return MultiChannel::Spec{
        .platform = *platform,
        .name = descriptor.channelName,
    };
}

QDataStream &operator<<(QDataStream &stream, const MultiChannel::Spec &spec)
{
    stream << spec.platform;
    stream << spec.name;
    return stream;
}

QDataStream &operator>>(QDataStream &stream, MultiChannel::Spec &spec)
{
    stream >> spec.platform;
    stream >> spec.name;
    return stream;
}

MultiChannel::Spec MultiChannel::ChildChannel::spec() const
{
    return {
        .platform = this->platform,
        .name = this->channel->getName(),
    };
}

ChildChannelDescriptor MultiChannel::ChildChannel::descriptor() const
{
    return this->spec().descriptor();
}

MultiChannel::MultiChannel(std::span<const Spec> channels,
                           MultiChannelIndicatorMode indicatorMode,
                           bool tintByPlatform, bool showTwitchOverlays,
                           bool combinedViewerCount,
                           std::span<const Spec> streamlinkPriority,
                           bool streamlinkFallback)
    : Channel(makeChannelName(channels, false), Type::Multi)
    , indicatorMode_(indicatorMode)
    , tintByPlatform_(tintByPlatform)
    , showTwitchOverlays_(showTwitchOverlays)
    , combinedViewerCount_(combinedViewerCount)
    , streamlinkFallback_(streamlinkFallback)
{
    for (const auto &spec : channels)
    {
        auto channel = resolveChannel(spec);
        std::vector<pajlada::Signals::ScopedConnection> connections;
        connections.emplace_back(channel->messageAppended.connect(
            [this](const auto &ptr, auto flags) {
                this->addMessage(ptr, MessageContext::Repost, flags);
            }));
        connections.emplace_back(
            channel->messagesAddedAtStart.connect([this](const auto &msgs) {
                if (this->hasMessages())
                {
                    this->fillInMissingMessages(msgs);
                }
                else
                {
                    this->addMessagesAtStart(msgs);
                }
            }));
        connections.emplace_back(channel->messageReplaced.connect(
            [this](size_t idx, const MessagePtr &prev,
                   const MessagePtr &replaced) {
                this->replaceMessage(idx, prev, replaced);
            }));
        connections.emplace_back(
            channel->filledInMessages.connect([this](const auto &msgs) {
                this->fillInMissingMessages(msgs);
            }));
        connections.emplace_back(channel->displayNameChanged.connect([this] {
            this->refreshDisplayName();
        }));
        this->channels_.emplace_back(ChildChannel{
            .platform = spec.platform,
            .channel = std::move(channel),
            .connections = std::move(connections),
        });
    }
    if (streamlinkPriority.empty())
    {
        this->streamlinkPriority_.reserve(channels.size());
        const QString value = getSettings()->sourcePriority.getValue();
        const QStringList platformNames =
            value.split('\n', Qt::SkipEmptyParts);
        QSet<QString> added;

        auto platformName = [](MultiChannel::Platform platform) {
            switch (platform)
            {
                case MultiChannel::Platform::Twitch:
                    return QStringLiteral("Twitch");
                case MultiChannel::Platform::Kick:
                    return QStringLiteral("Kick");
                case MultiChannel::Platform::YouTube:
                    return QStringLiteral("YouTube");
            }
            return QString();
        };

        for (const auto &name : platformNames)
        {
            for (const auto &channel : this->channels_)
            {
                const auto spec = channel.spec();
                if (platformName(spec.platform).compare(name,
                                                        Qt::CaseInsensitive) ==
                        0 &&
                    !added.contains(name.toCaseFolded()))
                {
                    this->streamlinkPriority_.push_back(spec);
                    added.insert(name.toCaseFolded());
                }
            }
        }
        for (const auto &channel : this->channels_)
        {
            const auto spec = channel.spec();
            if (!added.contains(
                    platformName(spec.platform).toCaseFolded()))
            {
                this->streamlinkPriority_.push_back(spec);
            }
        }
    }
    else
    {
        for (const auto &spec : streamlinkPriority)
        {
            for (const auto &channel : this->channels_)
            {
                auto channelSpec = channel.spec();
                if (!spec.matches(channelSpec))
                {
                    continue;
                }

                const auto alreadyAdded =
                    std::any_of(this->streamlinkPriority_.begin(),
                                this->streamlinkPriority_.end(),
                                [&channelSpec](const Spec &addedSpec) {
                                    return addedSpec.matches(channelSpec);
                                });
                if (!alreadyAdded)
                {
                    this->streamlinkPriority_.push_back(std::move(channelSpec));
                }
                break;
            }
        }
    }
    this->refreshDisplayName();

    for (size_t i = 0; i < this->channels_.size(); i++)
    {
        if (this->channels_[i].channel->isWritable())
        {
            this->activeChannel_ = i;
            break;
        }
    }

    QVarLengthArray<std::vector<MessagePtr>, 4> snapshots;
    QVarLengthArray<std::span<const MessagePtr>, 4> snapshotViews;
    for (const auto &chan : this->channels_)
    {
        snapshotViews.emplace_back(
            snapshots.emplace_back(chan.channel->getMessageSnapshot()));
    }
    this->mergeFrom(snapshotViews);
}

const QString &MultiChannel::getDisplayName() const
{
    return this->computedName;
}

const QString &MultiChannel::getLocalizedName() const
{
    return this->computedName;
}

std::span<const MultiChannel::ChildChannel> MultiChannel::channels() const
{
    return this->channels_;
}

std::span<const MultiChannel::Spec> MultiChannel::streamlinkPriority() const
{
    return this->streamlinkPriority_;
}

void MultiChannel::setStreamlinkPriority(std::span<const Spec> priority)
{
    this->streamlinkPriority_.assign(priority.begin(), priority.end());
}

bool MultiChannel::streamlinkFallback() const
{
    return this->streamlinkFallback_;
}

void MultiChannel::setStreamlinkFallback(bool enabled)
{
    this->streamlinkFallback_ = enabled;
}

const MultiChannel::ChildChannel *MultiChannel::activeChannel() const
{
    if (this->activeChannel_ >= this->channels_.size())
    {
        return nullptr;
    }
    return &this->channels_[this->activeChannel_];
}

size_t MultiChannel::activeChannelIndex() const
{
    return this->activeChannel_;
}

void MultiChannel::setActiveChannelIndex(size_t index)
{
    const auto boundedIndex = this->channels_.empty()
                                  ? size_t{0}
                                  : std::min(index, this->channels_.size() - 1);

    if (this->activeChannel_ == boundedIndex)
    {
        return;
    }

    this->activeChannel_ = boundedIndex;
    this->activeChannelChanged.invoke();
}

bool MultiChannel::isEmpty() const
{
    return false;
}

bool MultiChannel::canSendMessage() const
{
    const auto *active = this->activeChannel();
    if (active)
    {
        return active->channel->canSendMessage();
    }
    return false;
}

bool MultiChannel::isWritable() const
{
    const auto *active = this->activeChannel();
    if (active)
    {
        return active->channel->isWritable();
    }
    return false;
}

void MultiChannel::sendMessage(const QString &message)
{
    const auto *active = this->activeChannel();
    if (active)
    {
        active->channel->sendMessage(message);
    }
}

bool MultiChannel::isMod() const
{
    const auto *active = this->activeChannel();
    if (active)
    {
        return active->channel->isMod();
    }
    return false;
}

bool MultiChannel::isBroadcaster() const
{
    const auto *active = this->activeChannel();
    if (active)
    {
        return active->channel->isBroadcaster();
    }
    return false;
}

bool MultiChannel::hasModRights() const
{
    const auto *active = this->activeChannel();
    if (active)
    {
        return active->channel->hasModRights();
    }
    return false;
}

bool MultiChannel::hasHighRateLimit() const
{
    const auto *active = this->activeChannel();
    if (active)
    {
        return active->channel->hasHighRateLimit();
    }
    return false;
}

bool MultiChannel::isLive() const
{
    return std::ranges::any_of(this->channels_, [](const auto &c) {
        return c.channel->isLive();
    });
}

bool MultiChannel::isRerun() const
{
    return std::ranges::any_of(this->channels_, [](const auto &c) {
        return c.channel->isRerun();
    });
}

bool MultiChannel::shouldIgnoreHighlights() const
{
    const auto *active = this->activeChannel();
    if (active)
    {
        return active->channel->shouldIgnoreHighlights();
    }
    return false;
}

bool MultiChannel::canReconnect() const
{
    return true;
}

void MultiChannel::reconnect()
{
    for (const auto &chan : this->channels_)
    {
        chan.channel->reconnect();
    }
}

QString MultiChannel::getCurrentStreamID() const
{
    const auto *active = this->activeChannel();
    if (active)
    {
        return active->channel->getCurrentStreamID();
    }
    return {};
}

MultiChannelIndicatorMode MultiChannel::indicatorMode() const
{
    return this->indicatorMode_;
}

bool MultiChannel::tintByPlatform() const
{
    return this->tintByPlatform_;
}

bool MultiChannel::showTwitchOverlays() const
{
    return this->showTwitchOverlays_;
}

bool MultiChannel::combinedViewerCount() const
{
    return this->combinedViewerCount_;
}

void MultiChannel::refreshDisplayName()
{
    if (this->channels_.empty())
    {
        this->setComputedName(u"empty"_s);
        return;
    }
    this->setComputedName(makeChannelName(this->channels_, true));
}

void MultiChannel::setComputedName(const QString &name)
{
    if (this->computedName == name)
    {
        return;
    }
    this->computedName = name;
    this->displayNameChanged.invoke();
}

bool platformMatches(MessagePlatform lhs, MultiChannel::Platform rhs) noexcept
{
    switch (lhs)
    {
        case MessagePlatform::AnyOrTwitch:
            return rhs == MultiChannel::Platform::Twitch;
        case MessagePlatform::Kick:
            return rhs == MultiChannel::Platform::Kick;
        case MessagePlatform::YouTube:
            return rhs == MultiChannel::Platform::YouTube;
    }
    return false;
}

}  // namespace chatterino
