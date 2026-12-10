// SPDX-FileCopyrightText: 2018 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "util/StreamLink.hpp"

#include "Application.hpp"
#include "common/LinkParser.hpp"
#include "common/QLogging.hpp"
#include "common/Version.hpp"
#include "singletons/Settings.hpp"
#include "singletons/WindowManager.hpp"
#include "providers/kick/KickChannel.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/youtube/YouTubeChannel.hpp"
#include "util/MultiChannel.hpp"
#include "widgets/dialogs/QualityPopup.hpp"
#include "widgets/dialogs/StreamLinkErrorPopup.hpp"
#include "widgets/Notebook.hpp"
#include "widgets/splits/Split.hpp"
#include "widgets/Window.hpp"

#include <QElapsedTimer>
#include <QErrorMessage>
#include <QFileInfo>
#include <QProcess>
#include <QStringBuilder>

#include <array>
#include <functional>
#include <memory>
#include <optional>

namespace {

using namespace chatterino;

QString getStreamlinkPath()
{
    if (getSettings()->streamlinkUseCustomPath)
    {
        const QString path = getSettings()->streamlinkPath;
        return path.trimmed() % "/" % STREAMLINK_BINARY_NAME;
    }

    return STREAMLINK_BINARY_NAME.toString();
}

void showStreamlinkNotFoundError()
{
    static auto *msg = new QErrorMessage;
    msg->setWindowTitle("Vibeyrino - streamlink not found");

    if (getSettings()->streamlinkUseCustomPath)
    {
        msg->showMessage("Unable to find Streamlink executable\nMake sure "
                         "your custom path is pointing to the DIRECTORY "
                         "where the streamlink executable is located");
    }
    else
    {
        msg->showMessage(
            "Unable to find Streamlink executable.\nIf you have Streamlink "
            "installed, you might need to enable the custom path option");
    }
}

QProcess *createStreamlinkProcess()
{
    auto *p = new QProcess;

    const auto path = getStreamlinkPath();

    if (Version::instance().isFlatpak())
    {
        p->setProgram("flatpak-spawn");
        p->setArguments({"--host", path});
    }
    else
    {
        p->setProgram(path);
    }

    p->setProcessChannelMode(QProcess::MergedChannels);

    QObject::connect(p, &QProcess::errorOccurred, [=](auto err) {
        if (err == QProcess::FailedToStart)
        {
            showStreamlinkNotFoundError();
        }
        else
        {
            qCWarning(chatterinoStreamlink) << "Error occurred" << err;
        }

        p->deleteLater();
    });

    QObject::connect(p,
                     static_cast<void (QProcess::*)(int, QProcess::ExitStatus)>(
                         &QProcess::finished),
                     [=](int, QProcess::ExitStatus) {
                         p->deleteLater();
                     });

    return p;
}

// Only treat fast non-zero exits as "stream unavailable" so closing a player
// long after playback started does not unexpectedly launch a fallback source.
constexpr qint64 STREAMLINK_FALLBACK_WINDOW_MS = 15000;

std::optional<QStringList> parseAvailableStreams(const QString &output)
{
    // Streamlink prints this on a successful listing and also when a
    // deliberately invalid quality (used to probe) makes it exit non-zero.
    // Warnings can follow that line, so search every line.
    const QString marker = QStringLiteral("Available streams: ");
    QString streamList;
    for (const auto &line : output.split(u'\n'))
    {
        const auto trimmed = line.trimmed();
        const auto pos = trimmed.indexOf(marker);
        if (pos >= 0)
        {
            streamList = trimmed.mid(pos + marker.size());
        }
    }
    if (streamList.isEmpty())
    {
        return std::nullopt;
    }

    QStringList options;
    const QStringList split = streamList.split(", ");

    for (auto i = split.length() - 1; i >= 0; i--)
    {
        QString option = split.at(i);
        if (option == "best)")
        {
            if (i == 0)
            {
                break;
            }
            // As it turns out, sometimes, one quality option can
            // be the best and worst quality at the same time.
            // Since we start loop from the end, we can check
            // that and act accordingly
            option = split.at(--i);
            // "900p60 (worst"
            options << option.left(option.length() - 7);
        }
        else if (option.endsWith(" (worst)"))
        {
            options << option.left(option.length() - 8);
        }
        else if (option.endsWith(" (best)"))
        {
            options << option.left(option.length() - 7);
        }
        else
        {
            options << option;
        }
    }

    return options;
}

QString streamlinkUrlForChild(const MultiChannel::ChildChannel &child)
{
    switch (child.platform)
    {
        case MultiChannel::Platform::Kick:
            if (auto *kick = dynamic_cast<KickChannel *>(child.channel.get()))
            {
                return u"https://kick.com/" % kick->slug();
            }
            return {};
        case MultiChannel::Platform::YouTube:
            if (auto *youtube =
                    dynamic_cast<YouTubeChannel *>(child.channel.get()))
            {
                return youtube->streamUrl();
            }
            return {};
        case MultiChannel::Platform::Twitch:
            return u"https://www.twitch.tv/" % child.channel->getName();
    }
    return {};
}

void getStreamQualitiesFallback(const QStringList &urls, size_t index,
                                std::function<void(QString, QStringList)> cb)
{
    if (index >= static_cast<size_t>(urls.size()))
    {
        if (!urls.isEmpty())
        {
            StreamLinkErrorPopup::showError(
                urls.constLast(),
                "No configured Streamlink source is available.");
        }
        return;
    }

    auto *p = createStreamlinkProcess();
    auto output = std::make_shared<QString>();
    QObject::connect(p, &QProcess::readyReadStandardOutput, p, [p, output] {
        output->append(QString::fromUtf8(p->readAllStandardOutput()));
    });
    QObject::connect(
        p,
        static_cast<void (QProcess::*)(int, QProcess::ExitStatus)>(
            &QProcess::finished),
        [=](int, QProcess::ExitStatus) {
            output->append(QString::fromUtf8(p->readAllStandardOutput()));
            // The probe asks for a fake quality, so a live channel exits
            // non-zero while still printing its stream list.
            if (auto options = parseAvailableStreams(*output))
            {
                cb(urls.at(static_cast<int>(index)), *options);
                return;
            }

            getStreamQualitiesFallback(urls, index + 1, cb);
        });

    p->setArguments(p->arguments() +
                    QStringList{urls.at(static_cast<int>(index)),
                                "--default-stream=KKona"});
    p->start();
}

}  // namespace

namespace chatterino {

void getStreamQualities(const QString &channelURL,
                        std::function<void(QStringList)> cb)
{
    auto *p = createStreamlinkProcess();
    auto output = std::make_shared<QString>();
    QObject::connect(p, &QProcess::readyReadStandardOutput, p, [p, output] {
        output->append(QString::fromUtf8(p->readAllStandardOutput()));
    });

    QObject::connect(
        p,
        static_cast<void (QProcess::*)(int, QProcess::ExitStatus)>(
            &QProcess::finished),
        [=](int exitCode, QProcess::ExitStatus) {
            output->append(QString::fromUtf8(p->readAllStandardOutput()));
            if (exitCode != 0)
            {
                qCWarning(chatterinoStreamlink) << "Got error code" << exitCode;
            }
            auto options = parseAvailableStreams(*output);
            if (!options)
            {
                StreamLinkErrorPopup::showError(channelURL, *output);
                return;
            }

            cb(*options);
        });

    p->setArguments(p->arguments() +
                    QStringList{channelURL, "--default-stream=KKona"});

    p->start();
}

void openStreamlink(const QString &url, const QString &quality,
                    QStringList extraArguments)
{
    auto *proc = createStreamlinkProcess();
    QObject::connect(proc, &QProcess::finished,
                     [=](int exitCode, QProcess::ExitStatus /*exitStatus*/) {
                         if (exitCode != 0)
                         {
                             StreamLinkErrorPopup::showError(
                                 url, proc->readAllStandardOutput());
                         }
                     });

    auto arguments = proc->arguments()
                     << std::move(extraArguments) << url << quality;

    arguments.removeAll(QString());

    QString additionalOptions = getSettings()->streamlinkOpts.getValue();
    arguments << QProcess::splitCommand(additionalOptions);

    proc->setArguments(arguments);
    proc->start();
}

namespace {

void openStreamlinkFallback(const QStringList &urls, size_t index,
                            const QString &quality,
                            QStringList extraArguments)
{
    if (index >= static_cast<size_t>(urls.size()))
    {
        if (!urls.isEmpty())
        {
            StreamLinkErrorPopup::showError(
                urls.constLast(), "No configured Streamlink source is available.");
        }
        return;
    }

    auto *proc = createStreamlinkProcess();
    QElapsedTimer runTimer;
    runTimer.start();

    QObject::connect(
        proc, &QProcess::finished,
        [=](int exitCode, QProcess::ExitStatus /*exitStatus*/) {
            if (exitCode == 0)
            {
                return;
            }

            if (runTimer.elapsed() > STREAMLINK_FALLBACK_WINDOW_MS)
            {
                StreamLinkErrorPopup::showError(
                    urls.at(static_cast<int>(index)),
                    proc->readAllStandardOutput());
                return;
            }

            openStreamlinkFallback(urls, index + 1, quality, extraArguments);
        });

    auto arguments = proc->arguments()
                     << extraArguments
                     << urls.at(static_cast<int>(index)) << quality;
    arguments.removeAll(QString());

    QString additionalOptions = getSettings()->streamlinkOpts.getValue();
    arguments << QProcess::splitCommand(additionalOptions);
    proc->setArguments(arguments);
    proc->start();
}

void buildQualityOptions(StreamLinkPreferredQuality preferredQuality,
                         QString &quality, QStringList &args)
{
    QString exclude;

    if (preferredQuality == StreamLinkPreferredQuality::High)
    {
        exclude = ">720p30";
        quality = "high,best";
    }
    else if (preferredQuality == StreamLinkPreferredQuality::Medium)
    {
        exclude = ">540p30";
        quality = "medium,best";
    }
    else if (preferredQuality == StreamLinkPreferredQuality::Low)
    {
        exclude = ">360p30";
        quality = "low,best";
    }
    else if (preferredQuality == StreamLinkPreferredQuality::AudioOnly)
    {
        quality = "audio,audio_only";
    }
    else
    {
        quality = "best";
    }

    if (!exclude.isEmpty())
    {
        args << "--stream-sorting-excludes" << exclude;
    }
}

void openStreamlinkUrl(Channel *noticeChannel, const QString &url,
                       const QString &noticeTarget = {})
{
    if (noticeChannel != nullptr)
    {
        const auto &target = noticeTarget.isEmpty() ? url : noticeTarget;
        noticeChannel->addSystemMessage(
            QString("Opening %1 in Streamlink ...").arg(target));
    }

    const auto preferredQuality = getSettings()->preferredQuality.getEnum();
    if (preferredQuality == StreamLinkPreferredQuality::Choose)
    {
        getStreamQualities(url, [=](QStringList qualityOptions) {
            QualityPopup::showDialog(url, qualityOptions);
        });
        return;
    }

    QStringList args;
    QString quality;
    buildQualityOptions(preferredQuality, quality, args);
    openStreamlink(url, quality, args);
}

}  // namespace

void openStreamlinkForMultiChannel(MultiChannel &channel)
{
    if (!channel.streamlinkFallback())
    {
        if (const auto *active = channel.activeChannel())
        {
            const auto url = streamlinkUrlForChild(*active);
            if (!url.isEmpty())
            {
                openStreamlinkUrl(&channel, url);
            }
        }
        return;
    }

    QStringList urls;
    for (const auto &spec : channel.streamlinkPriority())
    {
        for (const auto &child : channel.channels())
        {
            if (!child.spec().matches(spec))
            {
                continue;
            }

            const auto url = streamlinkUrlForChild(child);
            if (!url.isEmpty() && !urls.contains(url))
            {
                urls << url;
            }
        }
    }

    if (urls.isEmpty())
    {
        return;
    }

    channel.addSystemMessage(
        QString("Opening %1 in Streamlink ...").arg(urls.join(" ")));

    auto preferredQuality = getSettings()->preferredQuality.getEnum();
    if (preferredQuality == StreamLinkPreferredQuality::Choose)
    {
        getStreamQualitiesFallback(
            urls, 0, [=](const QString &successfulUrl,
                         QStringList qualityOptions) {
                QualityPopup::showDialog(successfulUrl, qualityOptions);
            });
        return;
    }

    QStringList args;
    QString quality;
    buildQualityOptions(preferredQuality, quality, args);

    openStreamlinkFallback(urls, 0, quality, args);
}

void openStreamlinkForChannelOrUrl(const QString &channelOrUrl,
                                   QStringView prefixURL)
{
    Channel *noticeChannel = nullptr;
    SplitContainer *currentPage = getApp()
                                      ->getWindows()
                                      ->getLastSelectedWindow()
                                      ->getNotebook()
                                      .getSelectedPage();
    if (currentPage != nullptr)
    {
        auto *currentSplit = currentPage->getSelectedSplit();
        if (currentSplit != nullptr)
        {
            noticeChannel = currentSplit->getChannel().get();
        }
    }

    QString url;
    if (linkparser::parse(channelOrUrl).has_value())
    {
        url = channelOrUrl;
    }
    else
    {
        url = prefixURL % channelOrUrl;
    }

    openStreamlinkUrl(noticeChannel, url, channelOrUrl);
}

}  // namespace chatterino
