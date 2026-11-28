#pragma once

#include <QDateTime>
#include <QList>
#include <QMap>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVector>

#include <QSet>

#include <atomic>
#include <memory>
#include <thread>

#include "data_column.h"
#include "otf2_trace_reader.h"
#include "timeline_snapshot.h"

// Drop-in replacement for Database_Thread that serves a local OTF2 trace instead of the
// database. Slot and signal names / argument types match Database_Thread so that
// Cluster_Architecture can connect it with the same connect list; the observable
// behaviour of updateData / showDataFromTimePeriod / detailed_p2p_Query is mirrored.
//
// Stage 2: the load also builds a trace::TimelineStore within trace::memoryBudgetBytes():
// a complete store if it fits (full mode), else a pyramid-only overview (windowed mode) whose
// details are loaded on demand by requestDetail. Results arrive via timelineReady.
class Trace_Data_Source : public QObject
{
    Q_OBJECT

public:
    explicit Trace_Data_Source(const QString &tracePathOrUrl, QObject *parent = nullptr);
    ~Trace_Data_Source() override;

    // Windowed mode: detail windows kept in memory (the answered ones and the blocks loaded in
    // the background around the last request), their payload bytes, and the cap they stay under.
    int cachedDetailWindows() const { return int(m_cache.size()); }
    quint64 cachedDetailBytes() const;
    quint64 detailCacheLimitBytes() const;
    // Background loads still running (blocks around the last request).
    int prefetchesRunning() const { return int(m_prefetch.size()); }

    // Local time of the trace's realtime start; today 00:00:01 local if the trace has none.
    QDateTime startTimestamp() const;

public slots:
    void connectToDB();
    void threadbuildClusterComponents();
    void updateData(const int &time_display);
    void showDataFromTimePeriod(const QDateTime timestampA, const QDateTime timestampB);
    void clearDatabase();
    void selectEndTimestamp();
    void set_end_timestamp_db(QDateTime timestamp);
    void reset_actual_timestamp();
    void set_thread_running(bool running);

    // Windowed mode only (ignored in full mode / before the load): answers with a detail window
    // covering [fromNs, toNs] via timelineReady. A window kept in memory that covers it is
    // answered at once; a block being loaded in the background that covers it is awaited;
    // otherwise the trace is re-read for [fromNs, toNs] widened by 50 % on each side (capped by
    // the memory budget) and the background loads are cancelled. Afterwards blocks of
    // maxDetailWindowNs (every half window) are loaded in the background outward from the
    // request, alternately after and before it, kPrefetchWorkers at a time, until the memory
    // budget is used (budget - overview - one build); blocks farthest from the request are
    // dropped for nearer ones. Thread-safe: may be called from any thread; the read runs on
    // this object's thread. Only the latest request is answered; a read still running for an
    // older request is cancelled.
    void requestDetail(qint64 fromNs, qint64 toNs);
    // Emits the same data / detail signals as showDataFromTimePeriod for [fromNs, toNs]:
    // exact (TimelineStore::aggregate) if the full store or the loaded detail window covers
    // it, else whole seconds floor(from) .. ceil(to) - 1; then traceWindowShown with the
    // window actually shown.
    void showTraceWindow(qint64 fromNs, qint64 toNs);

signals:
    void connectedToDB(const bool &success);
    void clusterComponentsReady(const QMap<QString, QVector<int>> &map);
    void updateDataReady(const QList<DataColumn> &list);
    void updateDetailedP2P(QList<QVariantList>);
    void updateDetailedColl(QList<QVariantList>);
    void dbCleared();
    // bool = true for the start timestamp, false for the end timestamp
    void setTimestamp(QDateTime timestamp, bool start);

    void setFunctionsString(QString string);
    void setCommMatrixP2PSend(QVector<QVector<long>>);
    void setCommMatrixP2PRecv(QVector<QVector<long>>);
    void setCommMatrixCollSend(QVector<QVector<long>>);
    void setCommMatrixCollRecv(QVector<QVector<long>>);
    void setCommMatrixTotalSend(QVector<QVector<long>>);

    void loadFailed(QString message);
    void traceInfoReady(QString name, int ranks, double durationSeconds, int unmatched);
    // Share of the trace read so far (0 .. 100), each value at most once per read: the load
    // (detail = false, ends with 100 before timelineReady) and each detail read (detail = true;
    // a read that is superseded or cancelled stops early).
    void loadProgress(int percent, bool detail);
    // After the load, before timelineReady: the memory budget used (MB), where it came from
    // ("environment" = EDUMPI_TRACE_BUDGET_MB, "setting" = the Memory budget field,
    // "automatic" = half of availableMB), the memory available at the load (MB) and whether
    // the whole timeline fits (complete) or details are loaded on demand when zooming in.
    void memoryInfoReady(qint64 budgetMB, QString source, qint64 availableMB, bool complete);

    // After the load (before clusterComponentsReady) and after each detail load.
    void timelineReady(trace::TimelineSnapshot snapshot);
    void traceWindowShown(qint64 fromNs, qint64 toNs, bool exact);

private:
    // Emits updateDataReady with the rows of seconds [from, to] (empty if from > to).
    void emitRows(int from, int to);
    // Emits the detail signals (functions string, lists, matrices) for seconds [from, to].
    void emitDetails(int from, int to);
    void emitBucketRows(const QVector<const trace::BucketRow *> &rows);
    void emitDetailRows(const QVector<const trace::DetailRow *> &details);
    void processDetailRequest();

    // Background loading of detail blocks around m_focusNs (all on this object's thread except
    // the reads themselves).
    struct Prefetch {
        qint64 block = 0;  // index: [block * half, block * half + 2 * half)
        qint64 fromNs = 0;
        qint64 toNs = 0;
        quint64 reserve = 0; // bytes kept free for it while it is built
        std::atomic_bool cancel{false};
        std::shared_ptr<trace::TimelineStore> store; // result (null: failed / over its cap / cancelled)
        bool overBudget = false;
        std::thread worker;
    };
    void schedulePrefetch();
    void cancelPrefetch();
    void onPrefetchDone(Prefetch *task);
    std::shared_ptr<const trace::TimelineStore> cachedWindow(qint64 fromNs, qint64 toNs) const;
    void addToCache(const std::shared_ptr<const trace::TimelineStore> &store);
    // Drops cached windows farther from m_focusNs than keepWithinNs (farthest first) until
    // `needed` more bytes fit under the limit; false if they still do not.
    bool makeRoom(quint64 needed, qint64 keepWithinNs);
    qint64 distanceToFocus(qint64 fromNs, qint64 toNs) const;
    quint64 reservedBytes() const;
    void answerAwaitingRequest(const std::shared_ptr<const trace::TimelineStore> &store);
    // readOtf2 progress callback emitting loadProgress whenever the percentage changes.
    trace::ReadProgress progressReporter(bool detail);

    QString m_input;
    trace::TraceSummary m_summary;
    trace::TraceMeta m_meta;
    bool m_loaded = false;
    int m_matrixSize = 0;
    QDateTime m_start;

    bool m_started = false; // setTimestamp(start, true) already emitted
    int m_current = -1;     // current second of the live-style replay

    std::atomic_bool m_cancel{false};

    // Timeline (stage 2); written by the load, used on this object's thread.
    QString m_anchor;
    quint64 m_budget = 0;
    int m_rankCount = 0;
    qint64 m_maxDetailWindowNs = 0; // trace::maxDetailWindowNs for this trace and budget
    std::shared_ptr<const trace::TimelineStore> m_overview; // complete in full mode
    std::shared_ptr<const trace::TimelineStore> m_detailStore; // latest detail window
    // Detail windows kept (incl. m_detailStore), oldest first; see requestDetail.
    std::vector<std::shared_ptr<const trace::TimelineStore>> m_cache;
    std::vector<std::unique_ptr<Prefetch>> m_prefetch; // running background loads
    QSet<qint64> m_failedBlocks; // blocks over their cap: not tried again
    qint64 m_blockNs = 0;        // background block length (maxDetailWindowNs, halved when too dense)
    qint64 m_focusNs = 0;        // middle of the last request
    // A request waiting for a running background load that covers it (0 = none).
    quint64 m_awaitGen = 0;
    qint64 m_awaitFrom = 0;
    qint64 m_awaitTo = 0;
public:
    static constexpr int kPrefetchWorkers = 2;
private:
    // Windowed mode: checkpoints of the load, detail reads resume at the last one before
    // their window (empty in full mode).
    static constexpr int kIndexCheckpoints = 64;
    trace::TraceIndex m_index;
    std::atomic_bool m_windowed{false};

    // Detail requests (requestDetail may run on another thread).
    QMutex m_detailMutex;
    qint64 m_pendingFrom = 0;
    qint64 m_pendingTo = 0;
    std::atomic<quint64> m_detailGen{0}; // number of requests so far
    quint64 m_detailDone = 0;            // last request taken by processDetailRequest
    std::atomic_bool m_detailCancel{false};
};
