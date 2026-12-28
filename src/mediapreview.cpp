// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

#include "mediapreview.h"

#include <QAudioOutput>
#include <QMediaMetaData>
#include <QMediaPlayer>
#include <QUrl>

MediaPreview::~MediaPreview()
{
    if (m_player) {
        m_player->disconnect(this);
        m_player->stop();
    }
}

void MediaPreview::create()
{
    if (!qEnvironmentVariableIsSet("QT_MEDIA_BACKEND")) {
        qputenv("QT_MEDIA_BACKEND", "ffmpeg");
    }
    m_player = new QMediaPlayer(this);
    m_audio = new QAudioOutput(this);
    m_audio->setVolume(m_volume);
    m_audio->setMuted(m_muted);
    m_player->setAudioOutput(m_audio);
    m_player->setVideoOutput(m_output);

    connect(m_player, &QMediaPlayer::playbackStateChanged, this, &MediaPreview::playingChanged);
    connect(m_player, &QMediaPlayer::positionChanged, this, &MediaPreview::positionChanged);
    connect(m_player, &QMediaPlayer::durationChanged, this, &MediaPreview::changed);
    connect(m_player, &QMediaPlayer::metaDataChanged, this, &MediaPreview::readMetaData);
    connect(m_player, &QMediaPlayer::mediaStatusChanged, this, [this] {
        if (!m_active) {
            return;
        }
        // The current status, not the one in the signal: that may still refer to the previous file.
        const auto status = m_player->mediaStatus();
        if (status == QMediaPlayer::InvalidMedia) {
            Q_EMIT failed();
        } else if (status == QMediaPlayer::EndOfMedia) {
            Q_EMIT finished();
        } else if (!m_ready && (status == QMediaPlayer::LoadedMedia || status == QMediaPlayer::BufferedMedia)) {
            m_ready = true;
            readMetaData();
            Q_EMIT ready();
        }
    }, Qt::QueuedConnection);
}

void MediaPreview::open(const QString &path)
{
    if (path.isEmpty() && !m_active) {
        return;
    }
    m_active = false;
    m_ready = false;
    m_title.clear();
    m_artist.clear();
    m_cover = {};
    if (m_player) {
        m_player->stop();
        m_player->setSource({});
    }
    if (!path.isEmpty()) {
        if (!m_player) {
            create();
        }
        m_active = true;
    }
    Q_EMIT changed(); // QML creates the video output here
    if (m_active) {
        m_player->setSource(QUrl::fromLocalFile(path));
        m_player->play();
    }
}

void MediaPreview::readMetaData()
{
    if (!m_active) {
        return;
    }
    const QMediaMetaData data = m_player->metaData();
    m_title = data.stringValue(QMediaMetaData::Title);
    m_artist = data.stringValue(QMediaMetaData::ContributingArtist);
    if (m_artist.isEmpty()) {
        m_artist = data.stringValue(QMediaMetaData::AlbumArtist);
    }
    if (m_artist.isEmpty()) {
        m_artist = data.stringValue(QMediaMetaData::Author);
    }
    m_cover = data.value(QMediaMetaData::CoverArtImage).value<QImage>();
#if QT_VERSION < QT_VERSION_CHECK(6, 12, 0)
    if (m_cover.isNull()) { // where Qt 6.8 puts it
        m_cover = data.value(QMediaMetaData::ThumbnailImage).value<QImage>();
    }
#endif
    ++m_coverVersion;
    Q_EMIT changed();
}

bool MediaPreview::hasVideo() const
{
    return m_active && m_player->hasVideo();
}

QSize MediaPreview::videoSize() const
{
    if (!hasVideo()) {
        return {};
    }
    QSize size;
    int rotation = 0;
    const auto tracks = m_player->videoTracks();
    const int track = qMax(0, m_player->activeVideoTrack());
    for (const QMediaMetaData &data : {track < tracks.size() ? tracks.at(track) : QMediaMetaData(), m_player->metaData()}) {
        if (size.isEmpty()) {
            size = data.value(QMediaMetaData::Resolution).toSize();
        }
        if (rotation == 0) {
            rotation = data.value(QMediaMetaData::Orientation).toInt();
        }
    }
    return qAbs(rotation) % 180 == 90 ? size.transposed() : size;
}

bool MediaPreview::playing() const
{
    return m_active && m_player->playbackState() == QMediaPlayer::PlayingState;
}

qint64 MediaPreview::position() const
{
    return m_active ? m_player->position() : 0;
}

qint64 MediaPreview::duration() const
{
    return m_active ? m_player->duration() : 0;
}

void MediaPreview::setVolume(qreal volume)
{
    m_volume = qBound(0.0, volume, 1.0);
    m_muted = false;
    if (m_audio) {
        // Volume perception is logarithmic, the slider is not.
        m_audio->setVolume(QAudio::convertVolume(m_volume, QAudio::LogarithmicVolumeScale, QAudio::LinearVolumeScale));
        m_audio->setMuted(false);
    }
    Q_EMIT volumeChanged();
}

void MediaPreview::setMuted(bool muted)
{
    m_muted = muted;
    if (m_audio) {
        m_audio->setMuted(muted);
    }
    Q_EMIT volumeChanged();
}

void MediaPreview::setVideoOutput(QObject *output)
{
    m_output = output;
    if (m_player) {
        m_player->setVideoOutput(output);
    }
}

void MediaPreview::toggle()
{
    if (!m_active) {
        return;
    }
    if (playing()) {
        m_player->pause();
    } else {
        m_player->play();
    }
}

void MediaPreview::seek(qint64 position)
{
    if (m_active) {
        m_player->setPosition(qBound(qint64(0), position, qMax(qint64(0), duration() - 1)));
    }
}
