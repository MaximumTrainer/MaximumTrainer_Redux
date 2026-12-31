#pragma once

#include <QString>
#include <QtTest>

// Intervals.icu itself down (a 5xx, Cloudflare's 520 among them), or refusing
// more requests for now (429, after many builds), is not ours to fail on: the
// live check is skipped, loudly. 401/403 still fail.
#define MT_SKIP_IF_SERVICE_DOWN(httpStatus)                                                                   \
    do {                                                                                                      \
        if ((httpStatus) == 429 || ((httpStatus) >= 500 && (httpStatus) < 600))                               \
            QSKIP(qPrintable(QStringLiteral("intervals.icu answered %1: live check skipped").arg(httpStatus))); \
    } while (false)
