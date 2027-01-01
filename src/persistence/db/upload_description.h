#ifndef UPLOAD_DESCRIPTION_H
#define UPLOAD_DESCRIPTION_H

#include <QString>

/// What an uploaded ride says about itself: its own description, then where it
/// was ridden. \a kind is "Workout" or "Course".
inline QString uploadDescription(const QString &description, const QString &kind)
{
    const QString attribution = kind + QStringLiteral(
        " logged with MaximumTrainer - a free and open source cycling app: "
        "https://maximumtrainer.github.io/MaximumTrainer_Redux/");
    return description.isEmpty() ? attribution : description + QStringLiteral("\n\n") + attribution;
}

#endif // UPLOAD_DESCRIPTION_H
