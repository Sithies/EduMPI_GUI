#include "trace_data_source.h"

#include <QDate>
#include <QDebug>
#include <QMutexLocker>
#include <QThread>
#include <QTime>

#include <algorithm>
#include <limits>
#include <optional>
#include <tuple>

#include "memory_budget.h"
#include "timeline_builder.h"

using namespace trace;

namespace {

using Matrix = QVector<QVector<long>>;

// Decodes a coll_partnerranks bitmask exactly like Database_Thread::detailed_p2p_Query.
QVector<int> decodePartners(const QByteArray &bitmask)
{
    QVector<int> numbers;
    int bitIndex = 0;
    for (char byte : bitmask) {
        for (int i = 0; i < 8; i++) {
            if (byte & (1 << i)) {
                const int value = bitIndex + i;
                if (value <= 400)
                    numbers.append(value);
            }
        }
        bitIndex += 8;
    }
    return numbers;
}

// Grouping key of detail rows over several seconds (the DB's GROUP BY function,
// communicationtype, processrank, partnerrank, coll_algorithm, coll_partnerranks,
// communicationarea).
struct DetailGroupKey {
    QString commType;
    QString function;
    int rank;
    int partner;
    QByteArray collPartners;
    quint64 comm;
    bool operator<(const DetailGroupKey &o) const
    {
        return std::tie(commType, function, rank, partner, collPartners, comm)
            < std::tie(o.commType, o.function, o.rank, o.partner, o.collPartners, o.comm);
    }
};

// Sink for the load: buffers the addRank calls until begin(), then creates the TimelineBuilder
// (in front of agg) as a complete build with the plan's downgrade cap, so that it falls back
// to a pyramid-only overview only when the records really kept exceed the budget. Notes how
// many events had been read at the downgrade (setEventsRead from the read's progress) to
// measure the bytes per event.
class BudgetedTimelineSink : public TraceSink
{
public:
    BudgetedTimelineSink(TraceAggregator &agg, quint64 budget) : m_agg(agg), m_budget(budget) {}

    void addRank(int rank, const QString &node) override { m_ranks.append({rank, node}); }
    void begin(const TraceMeta &meta) override
    {
        m_plan = planTimelineLoad(int(m_ranks.size()), m_budget);
        m_builder.emplace(m_agg, 0, std::numeric_limits<qint64>::max(), true, m_plan.pyramidLevels);
        m_builder->setDowngradeCap(m_plan.downgradeCapBytes);
        for (const auto &r : std::as_const(m_ranks))
            m_builder->addRank(r.first, r.second);
        m_builder->begin(meta);
    }
    void addCall(const MpiCall &call) override { sink().addCall(call); noteDowngrade(); }
    void addSend(const P2PSend &send) override { sink().addSend(send); noteDowngrade(); }
    void addRecv(const P2PRecv &recv) override { sink().addRecv(recv); noteDowngrade(); }
    void addCollective(const Collective &coll) override { sink().addCollective(coll); noteDowngrade(); }
    void addUserRegion(const UserRegion &region) override { sink().addUserRegion(region); noteDowngrade(); }

    std::shared_ptr<const MatchState> saveMatchState() const override
    {
        return m_builder ? m_builder->saveMatchState() : nullptr;
    }
    void restoreMatchState(const std::shared_ptr<const MatchState> &state) override { sink().restoreMatchState(state); }

    void setEventsRead(quint64 events) { m_eventsRead = events; }
    int rankCount() const { return int(m_ranks.size()); }
    // Kept bytes per event before the downgrade; 0 if not downgraded or downgraded within the
    // first progress step (too few events to measure).
    double bytesPerEvent() const
    {
        if (!m_builder || !m_builder->downgraded() || m_eventsAtDowngrade == 0)
            return 0;
        return double(m_builder->keptBytesAtDowngrade()) / double(m_eventsAtDowngrade);
    }
    // Call after agg.finish(); null if begin() never ran.
    std::shared_ptr<TimelineStore> finish() { return m_builder ? m_builder->finish() : nullptr; }

private:
    TraceSink &sink()
    {
        if (!m_builder) // readOtf2 always calls begin() first; be defensive anyway
            begin(TraceMeta{});
        return *m_builder;
    }
    void noteDowngrade()
    {
        if (!m_noted && m_builder->downgraded()) {
            m_noted = true;
            m_eventsAtDowngrade = m_eventsRead;
        }
    }

    TraceAggregator &m_agg;
    quint64 m_budget;
    QVector<QPair<int, QString>> m_ranks;
    TimelineLoadPlan m_plan;
    std::optional<TimelineBuilder> m_builder;
    quint64 m_eventsRead = 0;
    quint64 m_eventsAtDowngrade = 0;
    bool m_noted = false;
};

qint64 floorDiv(qint64 a, qint64 b)
{
    return a / b - ((a % b != 0) && ((a < 0) != (b < 0)) ? 1 : 0);
}

constexpr qint64 kNsPerSecond = 1'000'000'000;

} // namespace

Trace_Data_Source::Trace_Data_Source(const QString &tracePathOrUrl, QObject *parent)
    : QObject(parent), m_input(tracePathOrUrl)
{
    qRegisterMetaType<trace::TimelineSnapshot>();
}

Trace_Data_Source::~Trace_Data_Source()
{
    cancelPrefetch(); // the background reads use this object's data: stop and join them
}

QDateTime Trace_Data_Source::startTimestamp() const
{
    if (m_start.isValid())
        return m_start;
    if (m_meta.realtimeStart.isValid())
        return m_meta.realtimeStart.toLocalTime();
    // Bottom_Bar treats a start time of 0 as "unset"; use a non-zero time of day.
    return QDateTime(QDate::currentDate(), QTime(0, 0, 1));
}

void Trace_Data_Source::connectToDB()
{
    emit connectedToDB(true);
}

void Trace_Data_Source::threadbuildClusterComponents()
{
    QString error;
    const QString anchor = resolveTracePath(m_input, &error);
    if (anchor.isEmpty()) {
        emit loadFailed(error.isEmpty() ? QStringLiteral("Cannot open trace: %1").arg(m_input) : error);
        return;
    }

    TraceAggregator agg;
    TraceMeta meta;
    const MemoryBudget memory = resolveMemoryBudget();
    const quint64 budget = memory.bytes;
    BudgetedTimelineSink sink(agg, budget);
    const ReadProgress report = progressReporter(false);
    const auto progress = [&sink, &report](quint64 done, quint64 total) {
        sink.setEventsRead(done);
        report(done, total);
    };
    // Checkpoints for detail reads (resume near the window instead of at the start); dropped
    // below if the whole timeline fits.
    TraceIndex index;
    ReadOptions options;
    options.cancel = &m_cancel;
    options.progress = progress;
    options.buildIndex = &index;
    options.indexCheckpoints = kIndexCheckpoints;
    // Reading and evaluating in parallel (two threads); with a single core it would only add
    // the hand-over.
    options.pipelined = QThread::idealThreadCount() >= 2;
    // Several reading threads when there are cores to spare (defaultReadThreads: at most 2,
    // EDUMPI_TRACE_READ_THREADS overrides); one reader as before otherwise.
    options.readThreads = 0;
    if (!readOtf2(anchor, sink, &meta, &error, options)) {
        emit loadFailed(error.isEmpty() ? QStringLiteral("Cannot read trace: %1").arg(anchor) : error);
        return;
    }

    m_meta = meta;
    m_summary = agg.finish(meta.traceLengthNs);
    m_overview = sink.finish();
    m_detailStore.reset();
    m_anchor = anchor;
    m_budget = budget;
    m_rankCount = sink.rankCount();
    m_start = QDateTime();
    m_start = startTimestamp();

    // Size the matrices defensively: every rank / partner referenced must be indexable.
    int n = m_summary.rankCount;
    for (const auto &rows : std::as_const(m_summary.rows))
        for (const BucketRow &r : rows)
            n = std::max(n, r.rank + 1);
    for (const auto &details : std::as_const(m_summary.details)) {
        for (const DetailRow &d : details) {
            n = std::max({n, d.rank + 1, d.partner + 1});
            for (int p : decodePartners(d.collPartners))
                n = std::max(n, p + 1);
        }
    }
    m_matrixSize = n;

    m_loaded = true;
    m_started = false;
    m_current = -1;
    m_windowed.store(m_overview && !m_overview->complete);
    m_index = m_windowed.load() ? std::move(index) : TraceIndex{};

    static const char *const kSources[] = {"environment", "setting", "automatic"};
    constexpr quint64 kMiB = 1024 * 1024;
    emit memoryInfoReady(qint64(budget / kMiB), QString::fromLatin1(kSources[memory.source]),
                         qint64(memory.availableBytes / kMiB), !m_windowed.load());
    emit traceInfoReady(m_meta.name, m_summary.rankCount, double(m_meta.traceLengthNs) / 1e9,
                        m_summary.unmatchedMessages);
    m_maxDetailWindowNs = maxDetailWindowNs(m_meta, m_rankCount, m_budget, sink.bytesPerEvent());
    TimelineSnapshot overview{m_overview};
    overview.maxDetailWindowNs = m_maxDetailWindowNs;
    emit timelineReady(overview);
    emit clusterComponentsReady(m_summary.nodes);
}

void Trace_Data_Source::updateData(const int &time_display)
{
    if (!m_loaded)
        return;

    const int last = int(std::min(m_summary.rows.size(), m_summary.details.size())) - 1;
    if (!m_started) {
        m_started = true;
        m_current = 0;
        emit setTimestamp(m_start, true);
    } else {
        m_current = std::min(m_current + 1, std::max(last, 0));
    }

    if (time_display == 0)
        emitRows(m_current, m_current);
    else if (time_display == 1)
        emitRows(0, m_current);
    else
        emitRows(1, 0); // unknown mode: like the DB's empty query, no rows
    emitDetails(m_current, m_current);
}

void Trace_Data_Source::showDataFromTimePeriod(const QDateTime timestampA, const QDateTime timestampB)
{
    if (!m_loaded)
        return;
    // Seconds relative to the trace start; emitRows / emitDetails intersect with the trace.
    auto second = [this](const QDateTime &t) {
        return int(std::clamp<qint64>(m_start.secsTo(t), -1, std::numeric_limits<int>::max()));
    };
    const int from = second(timestampA);
    const int to = second(timestampB);
    emitRows(from, to);
    emitDetails(from, to);
}

void Trace_Data_Source::emitRows(int from, int to)
{
    from = std::max(from, 0);
    to = std::min(to, int(m_summary.rows.size()) - 1);
    QVector<const BucketRow *> rows;
    for (int sec = from; sec <= to; ++sec)
        for (const BucketRow &r : m_summary.rows.at(sec))
            rows.append(&r);
    emitBucketRows(rows);
}

void Trace_Data_Source::emitBucketRows(const QVector<const BucketRow *> &rows)
{
    // (rank, isCollective) -> summed row; p2p before collective per rank, ranks ascending.
    QMap<QPair<int, bool>, DataColumn> sums;
    for (const BucketRow *rp : rows) {
        const BucketRow &r = *rp;
        const QPair<int, bool> key(r.rank, r.commType == QLatin1String("collective"));
        auto it = sums.find(key);
        if (it == sums.end()) {
            DataColumn dc;
            dc.proc_name = r.node;
            dc.comm_type = r.commType;
            dc.proc_rank = r.rank;
            dc.recv_datasize = 0;
            dc.send_datasize = 0;
            dc.late_sender = 0.0f;
            dc.late_receiver = 0.0f;
            dc.time_diff = 0.0f;
            it = sums.insert(key, dc);
        }
        it->recv_datasize += long(r.recvBytes);
        it->send_datasize += long(r.sendBytes);
        it->late_sender += float(r.lateSender);
        it->late_receiver += float(r.lateReceiver);
        it->time_diff += float(r.timeDiff);
    }
    emit updateDataReady(sums.values());
}

void Trace_Data_Source::emitDetails(int from, int to)
{
    from = std::max(from, 0);
    to = std::min(to, int(m_summary.details.size()) - 1);
    QVector<const DetailRow *> details;
    for (int sec = from; sec <= to; ++sec)
        for (const DetailRow &d : m_summary.details.at(sec))
            details.append(&d);
    emitDetailRows(details);
}

void Trace_Data_Source::emitDetailRows(const QVector<const DetailRow *> &details)
{
    QMap<DetailGroupKey, QPair<qint64, qint64>> groups; // -> (send, recv)
    for (const DetailRow *d : details) {
        auto &sum = groups[{d->commType, d->function, d->rank, d->partner, d->collPartners, d->comm}];
        sum.first += d->sendBytes;
        sum.second += d->recvBytes;
    }

    const int n = m_matrixSize;
    Matrix p2pSend(n, QVector<long>(n, 0));
    Matrix p2pRecv(n, QVector<long>(n, 0));
    Matrix collSend(n, QVector<long>(n, 0));
    Matrix collRecv(n, QVector<long>(n, 0));
    Matrix totalSend(n, QVector<long>(n, 0));
    auto inRange = [n](int i) { return i >= 0 && i < n; };

    QList<QVariantList> p2pList;
    QList<QVariantList> collList;
    QString s;

    for (auto it = groups.cbegin(); it != groups.cend(); ++it) {
        const DetailGroupKey &k = it.key();
        const long sendSize = long(it.value().first);
        const long recvSize = long(it.value().second);
        const int procRank = k.rank;
        const int partRank = k.partner;
        const QString communicator = m_meta.commNames.value(k.comm);

        if (k.commType == QLatin1String("p2p")) {
            // Same row as Database_Thread::detailed_p2p_Query: Cores3D draws a send/recv arrow
            // only for rows that moved data and filters them by communicator name.
            p2pList.append(QVariantList{k.function, procRank, partRank, qlonglong(sendSize),
                                        qlonglong(recvSize), communicator});
            // The DB skips MPI_Wait rows here: they carry partner -1 (bytes are on the
            // MPI_Irecv rows). Skip by that property, not by name.
            if (partRank < 0)
                continue;
            const QString fun = k.function + QStringLiteral(", ");
            if (!s.contains(fun))
                s.append(fun);
            if (!inRange(procRank) || !inRange(partRank))
                continue;
            if (sendSize > 0) {
                totalSend[procRank][partRank] += sendSize;
                p2pSend[procRank][partRank] += sendSize;
            }
            if (recvSize > 0)
                p2pRecv[procRank][partRank] += recvSize;
        } else if (k.commType == QLatin1String("collective")) {
            const QString algorithm; // not recorded in traces
            collList.append(QVariantList{k.function, procRank, algorithm, k.collPartners, communicator});
            const QString fun = k.function + QStringLiteral(" (") + algorithm + QStringLiteral("), ");
            if (!s.contains(fun))
                s.append(fun);

            if (!k.collPartners.isEmpty()) {
                const QVector<int> numbers = decodePartners(k.collPartners);
                if (numbers.isEmpty() || !inRange(procRank))
                    continue;
                const long send = sendSize > 0 ? sendSize / long(numbers.size()) : 0;
                for (int partner : numbers) {
                    if (!inRange(partner))
                        continue;
                    totalSend[procRank][partner] += send;
                    collSend[procRank][partner] += send;
                    collRecv[partner][procRank] += send;
                }
            }
        }
    }

    emit setFunctionsString(s);
    emit updateDetailedP2P(p2pList);
    emit updateDetailedColl(collList);

    emit setCommMatrixP2PSend(p2pSend);
    emit setCommMatrixP2PRecv(p2pRecv);
    emit setCommMatrixCollSend(collSend);
    emit setCommMatrixCollRecv(collRecv);

    emit setCommMatrixTotalSend(totalSend);
}

void Trace_Data_Source::clearDatabase()
{
    emit dbCleared();
}

void Trace_Data_Source::selectEndTimestamp()
{
    // The trace has a fixed end; nothing to wait for.
}

void Trace_Data_Source::set_end_timestamp_db(QDateTime)
{
    // Nothing to persist for a trace.
}

void Trace_Data_Source::reset_actual_timestamp()
{
    // Next updateData() shows second 0 again (without re-emitting the start timestamp,
    // like Database_Thread, which rewinds its current time to just before the start).
    if (m_started)
        m_current = -1;
}

void Trace_Data_Source::set_thread_running(bool running)
{
    m_cancel.store(!running);
    if (!running) {
        {
            QMutexLocker lock(&m_detailMutex);
            m_detailCancel.store(true);
        }
        // Background loads live on this object's thread.
        if (QThread::currentThread() == thread())
            cancelPrefetch();
        else
            QMetaObject::invokeMethod(this, &Trace_Data_Source::cancelPrefetch, Qt::QueuedConnection);
    }
}

void Trace_Data_Source::requestDetail(qint64 fromNs, qint64 toNs)
{
    if (!m_windowed.load())
        return;
    {
        QMutexLocker lock(&m_detailMutex);
        m_pendingFrom = std::min(fromNs, toNs);
        m_pendingTo = std::max(fromNs, toNs);
        ++m_detailGen;
        m_detailCancel.store(true); // a read for an older request stops early
    }
    if (QThread::currentThread() == thread())
        processDetailRequest();
    else
        QMetaObject::invokeMethod(this, &Trace_Data_Source::processDetailRequest, Qt::QueuedConnection);
}

trace::ReadProgress Trace_Data_Source::progressReporter(bool detail)
{
    return [this, detail, last = -1](quint64 done, quint64 total) mutable {
        const int percent = total == 0 ? 100 : int(std::min<quint64>(done, total) * 100 / total);
        if (percent == last)
            return;
        last = percent;
        emit loadProgress(percent, detail);
    };
}

void Trace_Data_Source::processDetailRequest()
{
    qint64 from = 0;
    qint64 to = 0;
    quint64 gen = 0;
    {
        QMutexLocker lock(&m_detailMutex);
        gen = m_detailGen.load();
        if (gen == m_detailDone)
            return; // already handled by an earlier invocation
        m_detailDone = gen;
        from = m_pendingFrom;
        to = m_pendingTo;
        m_detailCancel.store(m_cancel.load());
    }
    if (m_detailCancel.load() || !m_loaded) {
        // Stopped (set_thread_running(false)): answer with a null store so that a waiting
        // model leaves its loading state. A newer request (gen moved on) answers itself.
        if (gen == m_detailGen.load())
            emit timelineReady(TimelineSnapshot{nullptr, from, to});
        return;
    }

    m_focusNs = from + (to - from) / 2;
    m_awaitGen = 0;
    // Kept in memory (answered before or loaded in the background): answer at once.
    if (const auto cached = cachedWindow(from, to)) {
        m_detailStore = cached;
        emit timelineReady(TimelineSnapshot{m_detailStore, from, to});
        schedulePrefetch();
        return;
    }
    // Being loaded in the background: wait for it (onPrefetchDone answers).
    for (const auto &task : m_prefetch) {
        if (!task->cancel.load() && task->fromNs <= from && task->toNs >= to) {
            m_awaitGen = gen;
            m_awaitFrom = from;
            m_awaitTo = to;
            return;
        }
    }
    // Elsewhere: the background loads would only compete with this read.
    cancelPrefetch();

    // [from, to] widened by 50 % on each side; margins (then the window) shrunk to the cap.
    const qint64 len = std::max<qint64>(m_meta.traceLengthNs, 0);
    const qint64 maxLen = m_maxDetailWindowNs;
    const qint64 span = to - from;
    qint64 margin = span / 2;
    if (span + 2 * margin > maxLen)
        margin = std::max<qint64>(0, (maxLen - span) / 2);
    qint64 wFrom = from - margin;
    qint64 wTo = to + margin;
    if (wTo - wFrom > maxLen) {
        wFrom = from + span / 2 - maxLen / 2;
        wTo = wFrom + maxLen;
    }
    wFrom = std::clamp<qint64>(wFrom, 0, len);
    wTo = std::clamp<qint64>(wTo, wFrom, len);

    // m_maxDetailWindowNs assumes evenly spread events; in a dense phase the window can hold
    // far more. The builder stops at budget / 4 (cancelling the read); then the window is
    // halved once around the request (never below the request itself), and if that is still
    // too large the request is answered with a null store marked overBudget (the model then
    // stops waiting and re-requests only ranges at most half as long inside it).
    const quint64 cap = std::max<quint64>(m_budget / 4, 1);
    for (int attempt = 0; attempt < 2; ++attempt) {
        TraceAggregator agg;
        TimelineBuilder builder(agg, wFrom, wTo, true, 0);
        builder.setByteCap(cap, &m_detailCancel);
        TraceMeta meta;
        QString error;
        // Resume at the last checkpoint before the window. Progress: share of the events up to
        // the window end (the read stops there), estimated from the remaining time.
        ReadOptions options;
        options.cancel = &m_detailCancel;
        const int checkpoint = m_index.indexBefore(wFrom);
        options.resumeFrom = checkpoint >= 0 ? m_index.at(checkpoint) : nullptr;
        const qint64 startNs = checkpoint >= 0 ? m_index.timeNs(checkpoint) : 0;
        const double share = len > startNs ? std::clamp(double(wTo - startNs) / double(len - startNs), 0.01, 1.0) : 1.0;
        const ReadProgress report = progressReporter(true);
        options.progress = [&report, share](quint64 done, quint64 total) {
            if (done >= total) { // finished (or stopped after the window)
                report(total, total);
                return;
            }
            const double fraction = std::min(0.99, double(done) / (double(total) * share));
            report(quint64(fraction * double(total)), total);
        };
        const bool ok = readOtf2(m_anchor, builder, &meta, &error, options);
        if (gen != m_detailGen.load())
            return; // superseded: the newer request is answered instead
        if (m_cancel.load()) { // the source was stopped during the read
            emit timelineReady(TimelineSnapshot{nullptr, from, to});
            return;
        }
        std::shared_ptr<TimelineStore> store;
        if (ok && !builder.overBudget()) {
            agg.finish(meta.traceLengthNs);
            store = builder.finish();
        }
        if (store && store->bytesUsed() <= cap) {
            m_detailStore = store;
            addToCache(m_detailStore);
            emit timelineReady(TimelineSnapshot{m_detailStore, from, to});
            schedulePrefetch();
            return;
        }
        const bool overBudget = builder.overBudget() || store != nullptr; // store: larger than the cap
        if (!overBudget) {
            qWarning() << "Trace detail load failed:" << error;
            emit timelineReady(TimelineSnapshot{nullptr, from, to});
            return;
        }
        store.reset();
        {
            // The builder tripped m_detailCancel; clear it unless a newer request set it.
            QMutexLocker lock(&m_detailMutex);
            if (gen != m_detailGen.load())
                return;
            m_detailCancel.store(m_cancel.load());
        }
        const qint64 narrowed = std::max((wTo - wFrom) / 2, span);
        if (attempt > 0 || narrowed >= wTo - wFrom)
            break;
        wFrom = std::clamp<qint64>(from + span / 2 - narrowed / 2, 0, len);
        wTo = std::clamp<qint64>(wFrom + narrowed, wFrom, len);
    }
    qWarning() << "Trace detail window over the memory budget:" << from << to;
    TimelineSnapshot refused{nullptr, from, to};
    refused.overBudget = true; // a narrower request (zooming in) may still fit
    emit timelineReady(refused);
}

void Trace_Data_Source::showTraceWindow(qint64 fromNs, qint64 toNs)
{
    if (!m_loaded)
        return;
    const qint64 len = std::max<qint64>(m_meta.traceLengthNs, 0);
    const qint64 from = std::clamp<qint64>(std::min(fromNs, toNs), 0, len);
    const qint64 to = std::clamp<qint64>(std::max(fromNs, toNs), 0, len);

    auto covers = [from, to](const std::shared_ptr<const TimelineStore> &s) {
        return s && (s->complete || (from >= s->fromNs && to <= s->toNs && s->pyramid.levels == 0));
    };
    std::shared_ptr<const TimelineStore> store;
    if (m_overview && m_overview->complete)
        store = m_overview;
    else if (covers(m_detailStore))
        store = m_detailStore;
    else if (const auto cached = cachedWindow(from, to))
        store = cached;

    if (store) {
        const WindowAggregate w = store->aggregate(from, to);
        QVector<const BucketRow *> rows;
        for (const BucketRow &r : w.rows)
            rows.append(&r);
        QVector<const DetailRow *> details;
        for (const DetailRow &d : w.details)
            details.append(&d);
        emitBucketRows(rows);
        emitDetailRows(details);
        emit traceWindowShown(from, to, true);
        return;
    }

    // Not loaded in detail: whole seconds floor(from) .. ceil(to) - 1 (at least one second).
    const qint64 secFrom = floorDiv(from, kNsPerSecond);
    const qint64 secTo = std::max(secFrom, floorDiv(to + kNsPerSecond - 1, kNsPerSecond) - 1);
    const auto toInt = [](qint64 v) { return int(std::clamp<qint64>(v, -1, std::numeric_limits<int>::max())); };
    emitRows(toInt(secFrom), toInt(secTo));
    emitDetails(toInt(secFrom), toInt(secTo));
    emit traceWindowShown(secFrom * kNsPerSecond, (secTo + 1) * kNsPerSecond, false);
}

// ---------------------------------------------------------------------------------------------
// Detail windows kept in memory and loaded in the background (see requestDetail).

std::shared_ptr<const TimelineStore> Trace_Data_Source::cachedWindow(qint64 fromNs, qint64 toNs) const
{
    for (auto it = m_cache.rbegin(); it != m_cache.rend(); ++it) {
        const auto &s = *it;
        if (s && (s->complete || (fromNs >= s->fromNs && toNs <= s->toNs && s->pyramid.levels == 0)))
            return s;
    }
    return {};
}

quint64 Trace_Data_Source::cachedDetailBytes() const
{
    quint64 bytes = 0;
    for (const auto &s : m_cache)
        bytes += s ? s->bytesUsed() : 0;
    return bytes;
}

quint64 Trace_Data_Source::detailCacheLimitBytes() const
{
    // What the overview leaves of the budget, less room for building one window (budget / 4,
    // the builder's cap); at least that one window.
    const quint64 cap = std::max<quint64>(m_budget / 4, 1);
    const quint64 overview = m_overview ? m_overview->bytesUsed() : 0;
    return m_budget > overview + 2 * cap ? m_budget - overview - cap : cap;
}

quint64 Trace_Data_Source::reservedBytes() const
{
    quint64 bytes = 0;
    for (const auto &task : m_prefetch)
        bytes += task->reserve;
    return bytes;
}

qint64 Trace_Data_Source::distanceToFocus(qint64 fromNs, qint64 toNs) const
{
    if (m_focusNs >= fromNs && m_focusNs < toNs)
        return 0;
    return m_focusNs < fromNs ? fromNs - m_focusNs : m_focusNs - toNs + 1;
}

void Trace_Data_Source::addToCache(const std::shared_ptr<const TimelineStore> &store)
{
    if (!store || std::find(m_cache.begin(), m_cache.end(), store) != m_cache.end())
        return;
    m_cache.push_back(store);
    makeRoom(0, -1); // over the limit: the farthest others go
}

bool Trace_Data_Source::makeRoom(quint64 needed, qint64 keepWithinNs)
{
    const quint64 limit = detailCacheLimitBytes();
    // Only if dropping the windows farther than keepWithinNs makes enough room: else keep all.
    quint64 droppable = 0;
    for (const auto &s : m_cache)
        if (s != m_detailStore && distanceToFocus(s->fromNs, s->toNs) > keepWithinNs)
            droppable += s->bytesUsed();
    const quint64 used = cachedDetailBytes() + reservedBytes() + needed;
    if (used > limit && used - std::min(used, droppable) > limit)
        return false;
    while (cachedDetailBytes() + reservedBytes() + needed > limit) {
        auto farthest = m_cache.end();
        qint64 farthestDist = -1;
        for (auto it = m_cache.begin(); it != m_cache.end(); ++it) {
            if (*it == m_detailStore)
                continue; // the window shown last stays
            const qint64 d = distanceToFocus((*it)->fromNs, (*it)->toNs);
            if (d > farthestDist) {
                farthestDist = d;
                farthest = it;
            }
        }
        if (farthest == m_cache.end() || farthestDist <= keepWithinNs)
            return false;
        m_cache.erase(farthest);
    }
    return true;
}

void Trace_Data_Source::cancelPrefetch()
{
    for (const auto &task : m_prefetch)
        task->cancel.store(true);
    for (const auto &task : m_prefetch)
        if (task->worker.joinable())
            task->worker.join();
    m_prefetch.clear(); // their queued onPrefetchDone find nothing and return
}

void Trace_Data_Source::schedulePrefetch()
{
    if (!m_windowed.load() || m_cancel.load() || !m_loaded)
        return;
    const qint64 len = std::max<qint64>(m_meta.traceLengthNs, 0);
    // Half a detail window: quicker to read and to drop than whole windows, and any range up
    // to a quarter window (the time bar's cursor window and magnifier) lies inside one block.
    if (m_blockNs <= 0 || m_blockNs > m_maxDetailWindowNs / 2)
        m_blockNs = std::max<qint64>(1, m_maxDetailWindowNs / 2);
    const qint64 block = m_blockNs;
    if (block <= 0 || m_maxDetailWindowNs >= len)
        return;
    // Blocks of `block` ns, one every half block: any range up to half a block lies wholly
    // inside one of them.
    const qint64 half = std::max<qint64>(1, block / 2);
    const qint64 blocks = (len + half - 1) / half;
    const qint64 centre = std::clamp<qint64>(m_focusNs / half, 0, blocks - 1);
    const quint64 cap = std::max<quint64>(m_budget / 4, 1);
    // Room each load keeps free while it is built (its builder stops there): 1.5 × what a
    // block holds at the density of the windows loaded so far, at most the cap.
    double bytes = 0;
    double span = 0;
    for (const auto &s : m_cache) {
        bytes += double(s->bytesUsed());
        span += double(std::max<qint64>(1, s->toNs - s->fromNs));
    }
    const double expected = span > 0 ? bytes / span * double(block) : double(cap) / 2;
    const quint64 reserve = std::clamp<quint64>(quint64(expected * 1.5), 1, cap);

    // Outward from the block of the focus: same, after, before, 2 after, 2 before, ...
    for (qint64 k = 0; k <= 2 * blocks && int(m_prefetch.size()) < kPrefetchWorkers; ++k) {
        const qint64 offset = (k + 1) / 2 * (k % 2 == 1 ? 1 : -1);
        const qint64 idx = centre + offset;
        if (idx < 0 || idx >= blocks)
            continue;
        const qint64 bFrom = idx * half;
        const qint64 bTo = std::min(len, bFrom + block);
        if (m_failedBlocks.contains(idx) || cachedWindow(bFrom, bTo))
            continue;
        // Mostly inside a kept window (e.g. the one just read for a request): not worth it.
        qint64 covered = 0;
        for (const auto &w : m_cache)
            covered = std::max(covered, std::min(bTo, w->toNs) - std::max(bFrom, w->fromNs));
        if (covered * 4 >= (bTo - bFrom) * 3)
            continue;
        bool running = false;
        for (const auto &task : m_prefetch)
            running = running || task->block == idx;
        if (running)
            continue;
        // Full: only windows farther away than this block make room for it.
        if (!makeRoom(reserve, distanceToFocus(bFrom, bTo)))
            break;

        auto task = std::make_unique<Prefetch>();
        Prefetch *t = task.get();
        t->block = idx;
        t->fromNs = bFrom;
        t->toNs = bTo;
        t->reserve = reserve;
        const int checkpoint = m_index.indexBefore(bFrom);
        const auto resume = checkpoint >= 0 ? m_index.at(checkpoint) : nullptr;
        const QString anchor = m_anchor;
        t->worker = std::thread([this, t, anchor, resume] {
            TraceAggregator agg;
            TimelineBuilder builder(agg, t->fromNs, t->toNs, true, 0);
            builder.setByteCap(t->reserve, &t->cancel);
            TraceMeta meta;
            QString error;
            ReadOptions options;
            options.cancel = &t->cancel;
            options.resumeFrom = resume;
            const bool ok = readOtf2(anchor, builder, &meta, &error, options);
            if (builder.overBudget()) {
                t->overBudget = true;
            } else if (ok && !t->cancel.load()) {
                agg.finish(meta.traceLengthNs);
                auto store = builder.finish();
                if (store && store->bytesUsed() <= t->reserve)
                    t->store = std::move(store);
                else
                    t->overBudget = store != nullptr;
            }
            QMetaObject::invokeMethod(this, [this, t] { onPrefetchDone(t); }, Qt::QueuedConnection);
        });
        m_prefetch.push_back(std::move(task));
    }
}

void Trace_Data_Source::onPrefetchDone(Prefetch *task)
{
    auto it = std::find_if(m_prefetch.begin(), m_prefetch.end(), [task](const auto &p) { return p.get() == task; });
    if (it == m_prefetch.end())
        return; // cancelled and dropped meanwhile
    std::unique_ptr<Prefetch> done = std::move(*it);
    m_prefetch.erase(it);
    if (done->worker.joinable())
        done->worker.join();
    if (done->overBudget) {
        // Denser than the average the window cap assumes: halve the blocks (new grid), down to
        // 1/16 window; below that the block is given up.
        const qint64 minBlock = std::max<qint64>(1, m_maxDetailWindowNs / 16);
        if (done->toNs - done->fromNs == m_blockNs && m_blockNs / 2 >= minBlock) {
            m_blockNs /= 2;
            m_failedBlocks.clear();
        } else if (done->toNs - done->fromNs <= m_blockNs) {
            m_failedBlocks.insert(done->block);
        }
    }
    std::shared_ptr<const TimelineStore> store = std::move(done->store);
    if (store && !done->cancel.load() && !m_cancel.load()) {
        m_cache.push_back(store);
        answerAwaitingRequest(store);
        makeRoom(0, -1);
    }
    if (m_awaitGen != 0) {
        // The awaited block failed: read the request itself.
        bool stillComing = false;
        for (const auto &t : m_prefetch)
            stillComing = stillComing || (t->fromNs <= m_awaitFrom && t->toNs >= m_awaitTo);
        if (!stillComing && m_awaitGen == m_detailGen.load()) {
            QMutexLocker lock(&m_detailMutex);
            m_detailDone = m_awaitGen - 1; // processDetailRequest takes it up again
            m_awaitGen = 0;
            lock.unlock();
            processDetailRequest();
            return;
        }
    }
    schedulePrefetch();
}

void Trace_Data_Source::answerAwaitingRequest(const std::shared_ptr<const TimelineStore> &store)
{
    if (m_awaitGen == 0 || !store)
        return;
    if (m_awaitGen != m_detailGen.load()) {
        m_awaitGen = 0; // a newer request is queued and answers itself
        return;
    }
    if (m_awaitFrom < store->fromNs || m_awaitTo > store->toNs)
        return;
    m_awaitGen = 0;
    m_detailStore = store;
    emit timelineReady(TimelineSnapshot{store, m_awaitFrom, m_awaitTo});
}
