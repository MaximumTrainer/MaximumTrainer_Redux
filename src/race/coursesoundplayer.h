#ifndef COURSESOUNDPLAYER_H
#define COURSESOUNDPLAYER_H

#include <QObject>
#include <QThread>

#include "coursesound.h"

/// Plays a course's sounds (CourseSound::Mixer) on the default audio output,
/// from its own thread so a busy frame never makes them stutter. Silent where
/// there is no audio output.
class CourseSoundPlayer : public QObject
{
    Q_OBJECT

public:
    /// \a volumePercent 0..100.
    explicit CourseSoundPlayer(int volumePercent, QObject *parent = nullptr);
    ~CourseSoundPlayer() override;
    CourseSoundPlayer(const CourseSoundPlayer &) = delete;
    CourseSoundPlayer &operator=(const CourseSoundPlayer &) = delete;

    void setVolume(int percent);
    void setScene(const CourseSound::Scene &scene);

private:
    QThread m_thread;
    class Output;
    Output *m_output = nullptr;   // lives in m_thread
};

#endif // COURSESOUNDPLAYER_H
