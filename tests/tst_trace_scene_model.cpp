#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <limits>

#include "otf2_fixture.h"
#include "otf2_trace_reader.h"
#include "timeline_builder.h"
#include "trace_aggregator.h"
#include "trace_scene_model.h"
#include "trace_timeline_model.h"

using namespace trace;

namespace {

constexpr qint64 kMs = 1'000'000;
constexpr qint64 kAll = std::numeric_limits<qint64>::max();

std::shared_ptr<TimelineStore> build(const QString &anchor, bool keep = true, int levels = 4)
{
    TraceAggregator agg;
    TimelineBuilder builder(agg, 0, kAll, keep, levels);
    TraceMeta meta;
    QString error;
    if (!readOtf2(anchor, builder, &meta, &error)) {
        qWarning("%s", qPrintable(error));
        return {};
    }
    agg.finish(meta.traceLengthNs);
    return builder.finish();
}

void setWindow(TraceSceneModel &s, double fromMs, double toMs)
{
    s.setFromNs(qint64(fromMs * kMs));
    s.setToNs(qint64(toMs * kMs));
}

QVariantList ints(std::initializer_list<int> v)
{
    QVariantList out;
    for (int i : v)
        out.append(i);
    return out;
}

QVariantList cats(std::initializer_list<Category> v)
{
    QVariantList out;
    for (Category c : v)
        out.append(int(c));
    return out;
}

QVariantMap message(int sender, int receiver, double sendNs)
{
    return {{QStringLiteral("sender"), sender},
            {QStringLiteral("receiver"), receiver},
            {QStringLiteral("sendNs"), sendNs}};
}

bool hasHighlight(const QVariantList &arrows)
{
    for (const QVariant &a : arrows)
        if (a.toMap().value(QStringLiteral("highlight")).toBool())
            return true;
    return false;
}

} // namespace

class TstTraceSceneModel : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    QString m_ring4;
    QString m_many;
    QString m_wide; // 300 ranks in a ring: 300 rank pairs

private slots:
    void initTestCase()
    {
        QVERIFY(m_dir.isValid());
        QDir(m_dir.path()).mkpath(QStringLiteral("ring4"));
        QDir(m_dir.path()).mkpath(QStringLiteral("many"));
        QDir(m_dir.path()).mkpath(QStringLiteral("wide"));
        m_wide = writeManyMessagesOtf2(m_dir.filePath(QStringLiteral("wide")), 300, 2);
        QVERIFY(!m_wide.isEmpty());
        m_ring4 = writeRing4Otf2(m_dir.filePath(QStringLiteral("ring4")));
        m_many = writeManyMessagesOtf2(m_dir.filePath(QStringLiteral("many")), 4, 1000);
        QVERIFY(!m_ring4.isEmpty() && !m_many.isEmpty());
    }

    void categoriesAtWait()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        TraceSceneModel scene;
        scene.setModel(&model);
        setWindow(scene, 200, 201);
        QCOMPARE(scene.state(), QStringLiteral("exact"));
        QCOMPARE(scene.categories(),
                 cats({Category::Wait, Category::Compute, Category::Compute, Category::Compute}));
        QVERIFY(scene.arrows().isEmpty());
        QCOMPARE(scene.grouped(), false);
    }

    void arrowInFlight()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        TraceSceneModel scene;
        scene.setModel(&model);
        setWindow(scene, 401, 401.5);
        const QVariantList arrows = scene.arrows();
        QCOMPARE(arrows.size(), 1);
        const QVariantMap a = arrows[0].toMap();
        QCOMPARE(a.value(QStringLiteral("sender")).toInt(), 3);
        QCOMPARE(a.value(QStringLiteral("receiver")).toInt(), 0);
        QCOMPARE(a.value(QStringLiteral("bytes")).toLongLong(), 1000);
        QCOMPARE(a.value(QStringLiteral("count")).toInt(), 1);
        QCOMPARE(a.value(QStringLiteral("highlight")).toBool(), false);
        QCOMPARE(a.value(QStringLiteral("related")).toBool(), true);
        QVERIFY(scene.emphasisRanks().isEmpty());
        QVERIFY(scene.relatedRanks().isEmpty());
    }

    void highlightsSelectedMessage()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        TraceSceneModel scene;
        scene.setModel(&model);
        setWindow(scene, 401, 401.5);
        scene.setSelectedMessage(message(3, 0, 400e6));
        const QVariantList arrows = scene.arrows();
        QCOMPARE(arrows.size(), 1);
        QCOMPARE(arrows[0].toMap().value(QStringLiteral("highlight")).toBool(), true);
        const QVariantList emphasis = scene.emphasisRanks();
        QVERIFY(emphasis.contains(3));
        QVERIFY(emphasis.contains(0));
    }

    void selectedMessageOutsideWindow()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        TraceSceneModel scene;
        scene.setModel(&model);
        scene.setSelectedMessage(message(3, 0, 400e6));
        setWindow(scene, 1100, 1101);
        QVERIFY(!hasHighlight(scene.arrows()));
        QVERIFY(scene.emphasisRanks().isEmpty());

        scene.setSelectedRank(2);
        QCOMPARE(scene.emphasisRanks(), ints({2}));
    }

    void selectedRankWithoutMessages()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        TraceSceneModel scene;
        scene.setModel(&model);
        scene.setSelectedRank(1);
        setWindow(scene, 200, 201);
        QVERIFY(scene.arrows().isEmpty());
        QCOMPARE(scene.emphasisRanks(), ints({1}));
        QCOMPARE(scene.relatedRanks(), ints({1}));
    }

    void emphasisFollowsSelectedRank()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        TraceSceneModel scene;
        scene.setModel(&model);
        setWindow(scene, 200, 201);
        scene.setSelectedRank(0);
        QCOMPARE(scene.emphasisRanks(), ints({0}));
        QSignalSpy spy(&scene, &TraceSceneModel::sceneChanged);
        scene.setSelectedRank(1);
        QTRY_VERIFY(spy.count() >= 1);
        QCOMPARE(scene.emphasisRanks(), ints({1}));
    }

    void selectedRankMarksRelatedArrows()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        TraceSceneModel scene;
        scene.setModel(&model);
        setWindow(scene, 100, 101.5); // ring messages 0->1, 1->2, 2->3 in flight
        scene.setSelectedRank(1);
        int related = 0;
        for (const QVariant &v : scene.arrows()) {
            const QVariantMap a = v.toMap();
            const bool touches = a.value(QStringLiteral("sender")).toInt() == 1
                              || a.value(QStringLiteral("receiver")).toInt() == 1;
            QCOMPARE(a.value(QStringLiteral("related")).toBool(), touches);
            related += touches ? 1 : 0;
        }
        QCOMPARE(related, 2);
        QCOMPARE(scene.relatedRanks(), ints({0, 1, 2}));
    }

    void collectiveStarOnlyActiveRanks()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        TraceSceneModel scene;
        scene.setModel(&model);
        setWindow(scene, 1100, 1101);
        QVariantList stars = scene.stars();
        QCOMPARE(stars.size(), 1);
        QCOMPARE(stars[0].toMap().value(QStringLiteral("center")).toInt(), 0);
        QCOMPARE(stars[0].toMap().value(QStringLiteral("members")).toList(), ints({0, 1, 3}));

        setWindow(scene, 1200.5, 1200.6);
        stars = scene.stars();
        QCOMPARE(stars.size(), 1);
        QCOMPARE(stars[0].toMap().value(QStringLiteral("members")).toList(), ints({0, 1, 2, 3}));

        setWindow(scene, 200, 201);
        QVERIFY(scene.stars().isEmpty());

        setWindow(scene, 1300, 1301); // the MPI_Allreduce ended at 1201 ms
        QVERIFY(scene.stars().isEmpty());
    }

    void groupsManyMessages()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_many)});
        TraceSceneModel scene;
        scene.setModel(&model);
        scene.setFromNs(0);
        scene.setToNs(model.traceLengthNs());
        scene.setSelectedMessage(message(2, 3, 500 * 100'000.0)); // message 500 of rank 2
        QCOMPARE(scene.state(), QStringLiteral("exact"));
        QCOMPARE(scene.grouped(), true);
        const QVariantList arrows = scene.arrows();
        QCOMPARE(arrows.size(), 4);
        int sum = 0;
        int highlighted = 0;
        for (const QVariant &v : arrows) {
            const QVariantMap a = v.toMap();
            const int s = a.value(QStringLiteral("sender")).toInt();
            QCOMPARE(a.value(QStringLiteral("receiver")).toInt(), (s + 1) % 4);
            QCOMPARE(a.value(QStringLiteral("bytes")).toLongLong(), 1000 * 64);
            sum += a.value(QStringLiteral("count")).toInt();
            if (a.value(QStringLiteral("highlight")).toBool()) {
                ++highlighted;
                QCOMPARE(s, 2);
            }
        }
        QCOMPARE(sum, 4 * 1000);
        QCOMPARE(highlighted, 1);

        setWindow(scene, 0, 0.5); // 5 messages per rank: not grouped
        QCOMPARE(scene.grouped(), false);
        QCOMPARE(scene.arrows().size(), 4 * 5);
    }

    void groupedKeepsBusiestPairs()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_wide)});
        TraceSceneModel scene;
        scene.setModel(&model);
        scene.setFromNs(0);
        scene.setToNs(model.traceLengthNs());
        QCOMPARE(scene.grouped(), true);
        QCOMPARE(scene.pairCount(), 300);
        QCOMPARE(scene.arrows().size(), TraceSceneModel::kMaxArrows);
        QCOMPARE(scene.pairCount() > scene.arrows().size(), true);
    }

    void groupedKeepsSelection()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_wide)});
        TraceSceneModel scene;
        scene.setModel(&model);
        scene.setFromNs(0);
        scene.setToNs(model.traceLengthNs());
        scene.setSelectedRank(299);                       // pairs 298->299 and 299->0
        scene.setSelectedMessage(message(280, 281, 0.0)); // first message of rank 280
        bool hasIn = false, hasOut = false, highlighted = false;
        for (const QVariant &v : scene.arrows()) {
            const QVariantMap a = v.toMap();
            const int s = a.value(QStringLiteral("sender")).toInt();
            const int r = a.value(QStringLiteral("receiver")).toInt();
            hasIn = hasIn || (s == 298 && r == 299);
            hasOut = hasOut || (s == 299 && r == 0);
            if (a.value(QStringLiteral("highlight")).toBool()) {
                highlighted = true;
                QCOMPARE(s, 280);
            }
        }
        QVERIFY(hasIn);
        QVERIFY(hasOut);
        QVERIFY(highlighted);
        QVERIFY(scene.arrows().size() <= TraceSceneModel::kMaxArrows + 3);
        QVERIFY(scene.relatedRanks().contains(298));
    }

    void notGroupedHasNoPairCount()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        TraceSceneModel scene;
        scene.setModel(&model);
        setWindow(scene, 401, 401.5);
        QCOMPARE(scene.grouped(), false);
        QCOMPARE(scene.pairCount(), 0);
    }

    void coarseAndLoading()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4, false), -1, -1, 100 * kMs});
        TraceSceneModel scene;
        scene.setModel(&model);
        setWindow(scene, 0, 1000);
        QCOMPARE(scene.state(), QStringLiteral("coarse"));
        QCOMPARE(scene.categories().size(), 4);
        for (const QVariant &c : scene.categories())
            QVERIFY(c.toInt() >= 0);
        QVERIFY(scene.arrows().isEmpty());
        QVERIFY(scene.stars().isEmpty());

        setWindow(scene, 200, 201);
        QCOMPARE(scene.state(), QStringLiteral("loading"));
        QCOMPARE(scene.categories(), ints({-1, -1, -1, -1}));
        QVERIFY(scene.arrows().isEmpty());
    }

    void recomputesOnModelChange()
    {
        TraceTimelineModel model;
        TraceSceneModel scene;
        scene.setModel(&model);
        setWindow(scene, 200, 201);
        QVERIFY(scene.categories().isEmpty());
        QSignalSpy spy(&scene, &TraceSceneModel::sceneChanged);
        model.addSnapshot({build(m_ring4)});
        QTRY_VERIFY(spy.count() >= 1);
        QCOMPARE(scene.state(), QStringLiteral("exact"));
        QCOMPARE(scene.categories().size(), 4);
    }

    void barAtCursor()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        TraceSceneModel scene;
        scene.setModel(&model);
        setWindow(scene, 200, 201);
        const QVariantMap recv = scene.barAt(0);
        QCOMPARE(recv.value(QStringLiteral("function")).toString(), QStringLiteral("MPI_Recv"));
        QCOMPARE(recv.value(QStringLiteral("rank")).toInt(), 0);
        QCOMPARE(recv.value(QStringLiteral("startNs")).toDouble(), 101.0 * kMs);
        QVERIFY(recv.value(QStringLiteral("waitUs")).toDouble() > 0);
        QCOMPARE(recv.value(QStringLiteral("partner")).toInt(), 3);
        QCOMPARE(recv.value(QStringLiteral("bytes")).toDouble(), 1000.0);

        const QVariantMap compute = scene.barAt(1);
        QCOMPARE(compute.value(QStringLiteral("function")).toString(), QStringLiteral("Computation"));
        QCOMPARE(compute.value(QStringLiteral("rank")).toInt(), 1);

        setWindow(scene, 1100, 1101);
        QCOMPARE(scene.barAt(0).value(QStringLiteral("function")).toString(), QStringLiteral("MPI_Allreduce"));
    }

    void barAtWithoutData()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4, false), -1, -1, 100 * kMs});
        TraceSceneModel scene;
        scene.setModel(&model);
        setWindow(scene, 200, 201); // not loaded
        QVERIFY(scene.barAt(0).isEmpty());

        TraceTimelineModel full;
        full.addSnapshot({build(m_ring4)});
        scene.setModel(&full);
        setWindow(scene, 200, 201);
        QVERIFY(scene.barAt(9).isEmpty()); // no such rank
        QVERIFY(scene.barAt(-1).isEmpty());
    }

    void coalescesInputChanges()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        TraceSceneModel scene;
        scene.setModel(&model);
        QTest::qWait(10);
        QSignalSpy spy(&scene, &TraceSceneModel::sceneChanged);
        setWindow(scene, 401, 401.5);
        scene.setSelectedRank(0);
        scene.setSelectedMessage(message(3, 0, 400e6));
        QTRY_COMPARE(spy.count(), 1);
        QTest::qWait(10);
        QCOMPARE(spy.count(), 1);
        QVERIFY(hasHighlight(scene.arrows()));
    }
};

QTEST_GUILESS_MAIN(TstTraceSceneModel)
#include "tst_trace_scene_model.moc"
