#include "coursesoundplayer.h"

#ifdef GC_HAVE_QTMULTIMEDIA

#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QDebug>
#include <QFile>
#include <QIODevice>
#include <QMediaDevices>
#include <QMutex>
#include <QMutexLocker>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

namespace {

// A sound of ours: a 16-bit mono WAV file made for this, its samples after a 44-byte header.
CourseSound::Clip recorded(const QString &name)
{
    constexpr qsizetype kHeaderBytes = 44;
    constexpr qsizetype kRateAt = 24;
    constexpr float kFull = 32768.0f;
    CourseSound::Clip clip;
    QFile file(QStringLiteral(":/sound/") + name);
    const QByteArray wav = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    if (wav.size() <= kHeaderBytes) {
        qWarning() << "Course sounds: no" << file.fileName();
        return clip;
    }
    clip.rate = static_cast<float>(qFromLittleEndian<quint32>(wav.constData() + kRateAt));
    clip.samples.reserve(static_cast<std::size_t>((wav.size() - kHeaderBytes) / 2));
    for (qsizetype at = kHeaderBytes; at + 1 < wav.size(); at += 2)
        clip.samples.push_back(static_cast<float>(qFromLittleEndian<qint16>(wav.constData() + at)) / kFull);
    return clip;
}

std::shared_ptr<const CourseSound::Clips> animalClips()
{
    using CourseSound::Animal;
    static constexpr std::array<std::tuple<Animal, const char *, int>, CourseSound::kAnimals> kRecorded{{
        {Animal::Cow, "cow", 4},   {Animal::Sheep, "sheep", 3},     {Animal::Goat, "goat", 3},          {Animal::Dog, "dog", 2},
        {Animal::Goose, "goose", 3}, {Animal::CowBell, "cowbell", 2}, {Animal::SheepBell, "sheepbell", 2},
    }};
    auto clips = std::make_shared<CourseSound::Clips>();
    for (const auto &[animal, name, count] : kRecorded)
        for (int number = 1; number <= count; ++number) {
            CourseSound::Clip clip = recorded(QLatin1String(name) + QString::number(number));
            clip.animal = animal;
            clips->push_back(std::move(clip));
        }
    return clips;
}

} // namespace

// The endless sound the audio output reads, and that output.
class CourseSoundPlayer::Output : public QIODevice
{
public:
    explicit Output(int volumePercent) : m_volume(volumePercent) {}

    void setScene(const CourseSound::Scene &scene)
    {
        const QMutexLocker lock(&m_guard);
        m_scene = scene;
        m_sceneIsNew = true;
    }

    void setVolume(int percent)
    {
        const QMutexLocker lock(&m_guard);
        m_volume = percent;
    }

    // In the player's thread, as is all below.
    void begin()
    {
        open(QIODevice::ReadOnly);
        m_clips = animalClips();
        m_applause = std::make_shared<const CourseSound::Clip>(recorded(QStringLiteral("applause")));
        m_cobbles = std::make_shared<const CourseSound::Clip>(recorded(QStringLiteral("cobbles")));
        m_devices = std::make_unique<QMediaDevices>();
        connect(m_devices.get(), &QMediaDevices::audioOutputsChanged, this, [this]() {   // headphones in or out
            if (QMediaDevices::defaultAudioOutput() != m_device)
                play();
        });
        play();
    }
    void end()
    {
        m_sink.reset();
        m_devices.reset();
        close();
    }

    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return kAlwaysBytes + QIODevice::bytesAvailable(); }

protected:
    qint64 readData(char *data, qint64 maxSize) override
    {
        const int frameBytes = m_format.bytesPerFrame();
        if (!m_mixer || frameBytes <= 0)
            return 0;
        const qint64 frames = std::min<qint64>(maxSize / frameBytes, kMostFrames);
        {
            const QMutexLocker lock(&m_guard);
            if (std::exchange(m_sceneIsNew, false))   // an old one is behind the oars by now
                m_mixer->setScene(m_scene);
            m_mixer->setVolume(m_volume);
        }
        const auto samples = static_cast<std::size_t>(frames) * 2;
        m_samples.resize(samples);
        m_mixer->render(m_samples.data(), static_cast<std::size_t>(frames));
        if (m_format.sampleFormat() == QAudioFormat::Float) {
            std::memcpy(data, m_samples.data(), samples * sizeof(float));
        } else {
            m_whole.resize(samples);
            constexpr float kFull = 32767.0f;
            std::transform(m_samples.cbegin(), m_samples.cend(), m_whole.begin(),
                           [](float sample) { return static_cast<qint16>(std::lround(sample * kFull)); });
            std::memcpy(data, m_whole.data(), samples * sizeof(qint16));
        }
        return frames * frameBytes;
    }
    qint64 writeData(const char *, qint64) override { return -1; }

private:
    static constexpr qint64 kAlwaysBytes = 1 << 20;
    static constexpr qint64 kMostFrames = 4096;

    void play()
    {
        m_sink.reset();
        m_device = QMediaDevices::defaultAudioOutput();
        if (m_device.isNull()) {
            qInfo() << "Course sounds: no audio output";
            return;
        }
        m_format = QAudioFormat();
        m_format.setSampleRate(m_device.preferredFormat().sampleRate());
        m_format.setChannelCount(2);
        m_format.setSampleFormat(QAudioFormat::Float);
        if (!m_device.isFormatSupported(m_format))
            m_format.setSampleFormat(QAudioFormat::Int16);
        if (!m_device.isFormatSupported(m_format)) {
            qWarning() << "Course sounds: the audio output takes no stereo sound";
            return;
        }
        m_mixer = std::make_unique<CourseSound::Mixer>(m_format.sampleRate());
        m_mixer->setClips(m_clips);
        m_mixer->setLoops(m_applause, m_cobbles);
        {
            const QMutexLocker lock(&m_guard);
            m_sceneIsNew = true;
        }
        m_sink = std::make_unique<QAudioSink>(m_device, m_format);
        constexpr qint64 kBufferUs = 120'000;
        m_sink->setBufferSize(m_format.bytesForDuration(kBufferUs));
        m_sink->start(this);
        qInfo().noquote() << "Course sounds on" << m_device.description() << "at" << m_format.sampleRate() << "Hz";
    }

    int m_volume;
    QMutex m_guard;
    CourseSound::Scene m_scene;
    bool m_sceneIsNew = false;
    std::shared_ptr<const CourseSound::Clips> m_clips;
    std::shared_ptr<const CourseSound::Clip> m_applause, m_cobbles;
    std::unique_ptr<CourseSound::Mixer> m_mixer;
    std::vector<float> m_samples;
    std::vector<qint16> m_whole;
    QAudioFormat m_format;
    QAudioDevice m_device;
    std::unique_ptr<QMediaDevices> m_devices;
    std::unique_ptr<QAudioSink> m_sink;
};

CourseSoundPlayer::CourseSoundPlayer(int volumePercent, QObject *parent) : QObject(parent), m_output(new Output(volumePercent))
{
    m_output->moveToThread(&m_thread);
    connect(&m_thread, &QThread::started, m_output, [output = m_output]() { output->begin(); });
    connect(&m_thread, &QThread::finished, m_output, [output = m_output]() {
        output->end();
        output->deleteLater();
    });
    m_thread.setObjectName(QStringLiteral("CourseSound"));
    m_thread.start(QThread::HighPriority);
}

CourseSoundPlayer::~CourseSoundPlayer()
{
    m_thread.quit();
    m_thread.wait();
}

void CourseSoundPlayer::setVolume(int percent)
{
    m_output->setVolume(percent);
}

void CourseSoundPlayer::setScene(const CourseSound::Scene &scene)
{
    m_output->setScene(scene);
}

#else // no QtMultimedia (the browser build): silent

class CourseSoundPlayer::Output {};
CourseSoundPlayer::CourseSoundPlayer(int, QObject *parent) : QObject(parent) {}
CourseSoundPlayer::~CourseSoundPlayer() = default;
void CourseSoundPlayer::setVolume(int) {}
void CourseSoundPlayer::setScene(const CourseSound::Scene &) {}

#endif
