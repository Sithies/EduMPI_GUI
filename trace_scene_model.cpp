#include "trace_scene_model.h"

#include <QHash>
#include <QMap>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

#include "timeline_view_math.h"
#include "trace_timeline_model.h"

using namespace trace;

namespace {

struct Selection {
    bool valid = false;
    int sender = -1;
    int receiver = -1;
    qint64 sendNs = -1;
};

Selection parseSelection(const QVariant &v)
{
    Selection s;
    const QVariantMap m = v.toMap();
    if (m.isEmpty())
        return s;
    s.sender = m.value(QStringLiteral("sender"), -1).toInt();
    s.receiver = m.value(QStringLiteral("receiver"), -1).toInt();
    s.sendNs = qint64(std::llround(m.value(QStringLiteral("sendNs"), -1.0).toDouble()));
    s.valid = s.sender >= 0 && s.receiver >= 0 && s.sendNs >= 0;
    return s;
}

QVariantMap arrow(int sender, int receiver, quint64 bytes, int count, bool highlight, bool related)
{
    return {{QStringLiteral("sender"), sender},
            {QStringLiteral("receiver"), receiver},
            {QStringLiteral("bytes"), QVariant::fromValue<qlonglong>(qlonglong(bytes))},
            {QStringLiteral("count"), count},
            {QStringLiteral("highlight"), highlight},
            {QStringLiteral("related"), related}};
}

QVariantList toList(const std::set<int> &ranks)
{
    QVariantList out;
    for (int r : ranks)
        out.append(r);
    return out;
}

// Per communicator the ranks with a collective call overlapping [from, to), ascending.
QMap<quint64, QVector<int>> collectiveMembers(const TimelineStore &s, qint64 from, qint64 to)
{
    QMap<quint64, QVector<int>> out;
    for (const RankRow &row : s.rows) {
        const QVector<Activity> &acts = row.activities;
        // Activities starting before `to`; walk back to the first one of depth 0 starting at or
        // before `from` (nothing earlier reaches past its start).
        auto it = std::lower_bound(acts.begin(), acts.end(), to,
                                   [](const Activity &a, qint64 t) { return a.startNs < t; });
        QSet<quint64> seen;
        while (it != acts.begin()) {
            --it;
            const Activity &a = *it;
            if (a.category == Category::Collective && a.endNs > from && a.linkCount > 0
                && a.firstLink >= 0 && a.firstLink < row.links.size()) {
                const qint32 link = row.links[a.firstLink];
                if (link >= 0 && link < s.collectives.size()) {
                    const quint64 comm = s.collectives[link].comm;
                    if (!seen.contains(comm)) {
                        seen.insert(comm);
                        out[comm].append(row.rank);
                    }
                }
            }
            if (a.depth == 0 && a.startNs <= from)
                break;
        }
    }
    for (QVector<int> &m : out)
        std::sort(m.begin(), m.end());
    return out;
}

} // namespace

TraceSceneModel::TraceSceneModel(QObject *parent)
    : QObject(parent)
{
    m_notify.setSingleShot(true);
    m_notify.setInterval(0);
    connect(&m_notify, &QTimer::timeout, this, &TraceSceneModel::emitScene);
}

QObject *TraceSceneModel::model() const
{
    return m_model.data();
}

void TraceSceneModel::setModel(QObject *model)
{
    auto *m = qobject_cast<TraceTimelineModel *>(model);
    if (m == m_model)
        return;
    if (m_model)
        disconnect(m_model, nullptr, this, nullptr);
    m_model = m;
    if (m_model)
        connect(m_model, &TraceTimelineModel::changed, this, &TraceSceneModel::invalidate);
    emit modelChanged();
    invalidate();
}

void TraceSceneModel::setFromNs(qint64 ns)
{
    if (ns == m_fromNs)
        return;
    m_fromNs = ns;
    emit fromNsChanged();
    invalidate();
}

void TraceSceneModel::setToNs(qint64 ns)
{
    if (ns == m_toNs)
        return;
    m_toNs = ns;
    emit toNsChanged();
    invalidate();
}

void TraceSceneModel::setSelectedRank(int rank)
{
    rank = std::max(rank, -1);
    if (rank == m_selectedRank)
        return;
    m_selectedRank = rank;
    emit selectedRankChanged();
    invalidate();
}

void TraceSceneModel::setSelectedMessage(const QVariant &message)
{
    if (message == m_selectedMessage)
        return;
    m_selectedMessage = message;
    emit selectedMessageChanged();
    invalidate();
}

QString TraceSceneModel::state() const
{
    ensure();
    return m_state;
}

QVariantList TraceSceneModel::categories() const
{
    ensure();
    return m_categories;
}

QVariantList TraceSceneModel::arrows() const
{
    ensure();
    return m_arrows;
}

bool TraceSceneModel::grouped() const
{
    ensure();
    return m_grouped;
}

int TraceSceneModel::pairCount() const
{
    ensure();
    return m_pairCount;
}

QVariantList TraceSceneModel::stars() const
{
    ensure();
    return m_stars;
}

QVariantList TraceSceneModel::emphasisRanks() const
{
    ensure();
    return m_emphasis;
}

QVariantList TraceSceneModel::relatedRanks() const
{
    ensure();
    return m_related;
}

void TraceSceneModel::invalidate()
{
    m_dirty = true;
    if (!m_notify.isActive())
        m_notify.start();
}

void TraceSceneModel::ensure() const
{
    if (m_dirty)
        const_cast<TraceSceneModel *>(this)->compute();
}

void TraceSceneModel::emitScene()
{
    ensure();
    emit sceneChanged();
}

void TraceSceneModel::compute()
{
    m_dirty = false;
    m_state = QStringLiteral("loading");
    m_categories.clear();
    m_arrows.clear();
    m_grouped = false;
    m_pairCount = 0;
    m_stars.clear();

    std::set<int> emphasis;
    std::set<int> related;
    if (m_selectedRank >= 0) {
        emphasis.insert(m_selectedRank);
        related.insert(m_selectedRank);
    }
    auto finish = [&] {
        m_emphasis = toList(emphasis);
        m_related = m_selectedRank >= 0 ? toList(related) : QVariantList();
    };

    const std::shared_ptr<const TimelineStore> overview = m_model ? m_model->overview() : nullptr;
    if (!overview) {
        finish();
        return;
    }
    int maxRank = -1;
    for (const RankRow &row : overview->rows)
        maxRank = std::max(maxRank, row.rank);
    for (int r = 0; r <= maxRank; ++r)
        m_categories.append(-1);

    const qint64 from = m_fromNs;
    const qint64 to = m_toNs;
    if (to <= from) {
        finish();
        return;
    }

    const bool exact = m_model->covers(from, to);
    const qint64 maxWindow = m_model->maxDetailWindowNs();
    const std::shared_ptr<const TimelineStore> detail = exact ? m_model->detail() : nullptr;
    if (!exact && !(maxWindow > 0 && to - from > maxWindow)) {
        finish();
        return;
    }
    m_state = exact ? QStringLiteral("exact") : QStringLiteral("coarse");

    const QVector<ColumnSample> samples = rankStatesInWindow(*overview, detail.get(), from, to);
    for (int i = 0; i < samples.size() && i < overview->rows.size(); ++i) {
        const int rank = overview->rows[i].rank;
        if (rank >= 0)
            m_categories[rank] = int(samples[i].category);
    }

    const TimelineStore *store = overview->complete ? overview.get() : detail.get();
    if (!exact || !store) {
        finish();
        return;
    }

    // Messages in flight during [from, to): messagesInView takes a closed range.
    const Selection sel = parseSelection(m_selectedMessage);
    auto isSelected = [&](const Message &m) {
        return sel.valid && m.sender == sel.sender && m.receiver == sel.receiver && m.sendNs == sel.sendNs;
    };
    auto isRelated = [&](int sender, int receiver) {
        return m_selectedRank < 0 || sender == m_selectedRank || receiver == m_selectedRank;
    };
    auto note = [&](int sender, int receiver, bool highlight, bool rel) {
        if (highlight) {
            emphasis.insert(sender);
            emphasis.insert(receiver);
        }
        if (rel && m_selectedRank >= 0) {
            related.insert(sender);
            related.insert(receiver);
        }
    };

    QVector<int> idx = messagesInView(*store, -1, from, to - 1, kMaxArrows + 1);
    if (idx.size() > kMaxArrows) {
        m_grouped = true;
        idx = messagesInView(*store, -1, from, to - 1, std::numeric_limits<int>::max());
        struct Pair {
            quint64 bytes = 0;
            int count = 0;
            bool highlight = false;
        };
        QHash<quint64, Pair> pairs;
        QVector<quint64> order; // first appearance (send order)
        for (int i : idx) {
            const Message &m = store->messages[i];
            const quint64 key = (quint64(quint32(m.sender)) << 32) | quint32(m.receiver);
            auto found = pairs.find(key);
            if (found == pairs.end()) {
                found = pairs.insert(key, Pair{});
                order.append(key);
            }
            found->bytes += m.bytes;
            ++found->count;
            found->highlight = found->highlight || isSelected(m);
        }
        m_pairCount = int(order.size());
        // Too many pairs for a readable picture: the kMaxArrows pairs with the most bytes (ties:
        // send order), plus the pairs of the selected rank and of the selected message.
        QSet<quint64> keep;
        if (order.size() > kMaxArrows) {
            QVector<quint64> byBytes = order;
            std::stable_sort(byBytes.begin(), byBytes.end(),
                             [&](quint64 a, quint64 b) { return pairs[a].bytes > pairs[b].bytes; });
            for (int i = 0; i < kMaxArrows; ++i)
                keep.insert(byBytes[i]);
        }
        for (quint64 key : order) {
            const Pair &p = pairs[key];
            const int sender = int(key >> 32);
            const int receiver = int(quint32(key));
            const bool touchesSelected = m_selectedRank >= 0 && (sender == m_selectedRank || receiver == m_selectedRank);
            if (!keep.isEmpty() && !keep.contains(key) && !p.highlight && !touchesSelected)
                continue;
            const bool rel = isRelated(sender, receiver);
            m_arrows.append(arrow(sender, receiver, p.bytes, p.count, p.highlight, rel));
            note(sender, receiver, p.highlight, rel);
        }
    } else {
        for (int i : idx) {
            const Message &m = store->messages[i];
            const bool highlight = isSelected(m);
            const bool rel = isRelated(m.sender, m.receiver);
            m_arrows.append(arrow(m.sender, m.receiver, m.bytes, 1, highlight, rel));
            note(m.sender, m.receiver, highlight, rel);
        }
    }

    const QMap<quint64, QVector<int>> members = collectiveMembers(*store, from, to);
    for (const QVector<int> &m : members) {
        if (m.size() < 2)
            continue;
        QVariantList list;
        for (int r : m)
            list.append(r);
        m_stars.append(QVariantMap{{QStringLiteral("center"), m.first()}, {QStringLiteral("members"), list}});
    }
    finish();
}

QVariantMap TraceSceneModel::barAt(int rank) const
{
    // detail() is the overview itself when that holds the whole trace.
    const std::shared_ptr<const trace::TimelineStore> store = m_model ? m_model->detail() : nullptr;
    if (!store || rank < 0)
        return {};
    const trace::HitResult hit = trace::activityAt(*store, store->rowIndexOfRank(rank), m_fromNs);
    return hit.valid ? trace::hitDetails(*store, hit) : QVariantMap();
}
