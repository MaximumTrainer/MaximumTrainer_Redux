#ifndef RUN_IN_BACKGROUND_H
#define RUN_IN_BACKGROUND_H

#include <QObject>
#ifndef GC_WASM_BUILD
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#endif

/// Runs \a work on a worker thread and hands its result to \a done on
/// \a owner's thread (synchronously on WASM, which has no worker threads).
// The analyzer cannot see QObject parent ownership: the watcher is a child
// of owner and deletes itself when the work finishes.
// NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks)
template <typename Work, typename Done>
void runInBackground(QObject *owner, Work work, Done done)
{
#ifdef GC_WASM_BUILD
    Q_UNUSED(owner)
    done(work());
#else
    using Result = decltype(work());
    auto *watcher = new QFutureWatcher<Result>(owner);
    QObject::connect(watcher, &QFutureWatcherBase::finished, owner, [watcher, done] {
        done(watcher->result());
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run(work));
#endif
}
// NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)

#endif // RUN_IN_BACKGROUND_H
