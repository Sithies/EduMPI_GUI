// Manual benchmark of detail loads in windowed mode (not a test):
//   bench_trace_detail <anchor.otf2> [budgetMB] [idleMs]
// Loads the trace with EDUMPI_TRACE_BUDGET_MB = budgetMB, then requests detail windows the way
// a user moving around t does (step right / back / left / far jump / back) and prints how long
// each answer took. idleMs: time the event loop runs between requests (background loading).
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTextStream>
#include <QThread>

#include "trace_data_source.h"

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() < 2) {
        QTextStream(stderr) << "usage: bench_trace_detail <anchor.otf2> [budgetMB] [idleMs]\n";
        return 2;
    }
    qputenv("EDUMPI_TRACE_BUDGET_MB", (args.size() > 2 ? args[2] : QStringLiteral("2048")).toUtf8());
    const int idleMs = args.size() > 3 ? args[3].toInt() : 0;
    QTextStream out(stdout);

    Trace_Data_Source src(args[1]);
    trace::TimelineSnapshot overview;
    trace::TimelineSnapshot last;
    int answers = 0;
    QObject::connect(&src, &Trace_Data_Source::timelineReady, [&](const trace::TimelineSnapshot &s) {
        if (!overview.store)
            overview = s;
        else
            last = s;
        ++answers;
    });
    QElapsedTimer clock;
    clock.start();
    src.threadbuildClusterComponents();
    out << "load: " << clock.elapsed() << " ms\n";
    if (!overview.store || overview.store->complete) {
        out << "not windowed (complete store) - lower the budget\n";
        return 1;
    }
    const qint64 len = overview.store->traceLengthNs;
    const qint64 maxW = overview.maxDetailWindowNs;
    const qint64 w = std::max<qint64>(1, maxW / 4); // a timeline view / cursor window
    out << "overview " << (overview.store->bytesUsed() >> 20) << " MB\n";
    out << "trace length " << len / 1e9 << " s, max detail window " << maxW / 1e9 << " s, request " << w / 1e9 << " s\n";
    const qint64 p0 = len * 4 / 10;
    struct Step { const char *what; qint64 at; };
    const Step steps[] = {
        {"first at 40 %", p0}, {"step right", p0 + w}, {"back", p0}, {"step left", p0 - w},
        {"2 windows right", p0 + 2 * maxW / 3}, {"back", p0}, {"far jump 80 %", len * 8 / 10},
        {"back to 40 %", p0}, {"1 window left", p0 - maxW}, {"back", p0},
    };
    qint64 total = 0;
    for (const Step &s : steps) {
        if (idleMs > 0) {
            QElapsedTimer idle;
            idle.start();
            while (idle.elapsed() < idleMs) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
                QThread::msleep(5);
            }
        }
        const int before = answers;
        clock.restart();
        // As TraceTimelineModel: a range the last answer covers is not requested again.
        const bool reused = last.store && s.at >= last.store->fromNs && s.at + w <= last.store->toNs;
        if (!reused) {
            src.requestDetail(s.at, s.at + w);
            while (answers == before)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        }
        const qint64 ms = clock.elapsed();
        total += ms;
        out << QStringLiteral("%1 %2 s: %3 ms%4\n")
                   .arg(QString::fromLatin1(s.what), -16)
                   .arg(s.at / 1e9, 0, 'f', 3)
                   .arg(ms, 6)
                   .arg((reused ? QStringLiteral(" (still loaded)") : last.store ? QString() : QStringLiteral(" (no store)"))
                        + QStringLiteral("  [kept %1 windows, %2 MB of %3 MB, %4 loading]")
                              .arg(src.cachedDetailWindows())
                              .arg(src.cachedDetailBytes() >> 20)
                              .arg(src.detailCacheLimitBytes() >> 20)
                              .arg(src.prefetchesRunning()));
        out.flush();
    }
    out << "total: " << total << " ms\n";
    return 0;
}
