// SPDX-FileCopyrightText: 2026 ness1-contempt
// SPDX-License-Identifier: GPL-2.0-or-later

// Audio and video playback with Qt Multimedia (FFmpeg backend).
#pragma once

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QSize>

class QAudioOutput;
class QMediaPlayer;

class MediaPreview : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool hasVideo READ hasVideo NOTIFY changed)
    Q_PROPERTY(QString title READ title NOTIFY changed)
    Q_PROPERTY(QString artist READ artist NOTIFY changed)
    Q_PROPERTY(int coverVersion READ coverVersion NOTIFY changed) // 0 = no cover
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    Q_PROPERTY(qint64 position READ position NOTIFY positionChanged)
    Q_PROPERTY(qint64 duration READ duration NOTIFY changed)
    Q_PROPERTY(qreal volume READ volume WRITE setVolume NOTIFY volumeChanged)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY volumeChanged)

public:
    using QObject::QObject;
    ~MediaPreview() override;

    void open(const QString &path); // starts by itself; empty path = stop and release the file

    bool active() const { return m_active; }
    bool hasVideo() const;
    QSize videoSize() const; // already rotated as it must be shown
    QString title() const { return m_title; }
    QString artist() const { return m_artist; }
    QImage cover() const { return m_cover; }
    int coverVersion() const { return m_cover.isNull() ? 0 : m_coverVersion; }
    bool playing() const;
    qint64 position() const;
    qint64 duration() const;
    qreal volume() const { return m_volume; }
    void setVolume(qreal volume);
    bool muted() const { return m_muted; }
    void setMuted(bool muted);

    Q_INVOKABLE void setVideoOutput(QObject *output);
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void seek(qint64 position);

Q_SIGNALS:
    void changed();
    void playingChanged();
    void positionChanged();
    void volumeChanged();
    void ready(); // size and duration known
    void failed();
    void finished(); // reached the end by itself

private:
    void create();
    void readMetaData();

    QMediaPlayer *m_player = nullptr; // created at the first file: it loads FFmpeg
    QAudioOutput *m_audio = nullptr;
    QPointer<QObject> m_output;
    QString m_title;
    QString m_artist;
    QImage m_cover;
    int m_coverVersion = 0;
    qreal m_volume = 1;
    bool m_muted = false;
    bool m_active = false;
    bool m_ready = false;
};
