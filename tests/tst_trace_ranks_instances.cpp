#include <QtTest>

#include <cmath>

#include "cluster_node.h"
#include "cluster_rank.h"
#include "ranks_instances.h"
#include "timeline_store.h"
#include "trace_ranks_instances.h"

using trace::Category;

namespace {

// Layout as Cores3D.qml sets it for a node with n ranks (outer cube scale 1).
template <typename T>
void layout(T &inst, Cluster_Node &node)
{
    const int n = node.count();
    const int rc = int(std::ceil(std::pow(double(n), 1.0 / 3.0) - 1e-9));
    inst.setInstanceCount(n);
    inst.setInstanceRanks(&node);
    inst.setOuterCubeLength(100);
    inst.setInnerCubeCount(n);
    inst.setInnerCubeSpacing(0.45);
    inst.setRowsColumns(rc);
    inst.setInnerCubeScale(1.0 / rc * (1 - 0.45));
}

void fillNode(Cluster_Node &node, const QVector<int> &ids)
{
    for (int id : ids)
        node.addRank(new Cluster_Rank(&node, id));
}

QVariantList ints(std::initializer_list<int> v)
{
    QVariantList out;
    for (int i : v)
        out.append(i);
    return out;
}

// The instance table stores colours converted for rendering; compare with the same conversion.
struct Probe : QQuick3DInstancing
{
    static QString stored(const char *hex)
    {
        return calculateTableEntry({}, {1, 1, 1}, {}, QColor(QLatin1String(hex))).getColor().name();
    }
    QByteArray getInstanceBuffer(int *) override { return {}; }
};

QString colorOf(TraceRanksInstances &inst, int index)
{
    int count = 0;
    inst.instanceBuffer(&count);
    return inst.instanceColor(index).name();
}

} // namespace

class TstTraceRanksInstances : public QObject
{
    Q_OBJECT

private slots:
    void positionsMatchRanksInstances_data()
    {
        QTest::addColumn<int>("ranks");
        QTest::newRow("1") << 1;
        QTest::newRow("8") << 8;
        QTest::newRow("14") << 14;
    }

    void positionsMatchRanksInstances()
    {
        QFETCH(int, ranks);
        QVector<int> ids;
        for (int i = 0; i < ranks; ++i)
            ids.append(i);

        Cluster_Node node;
        fillNode(node, ids);
        Ranks_Instances ref;
        layout(ref, node);
        ref.set_p2pBool(false);
        ref.set_collBool(false);
        ref.setProperty("combobox", QStringLiteral("send/recv ratio (per proc)"));
        // Read the reference from its buffer: Ranks_Instances::getInstanceBuffer writes through
        // the count pointer unchecked, so instancePosition() (which passes null) would crash.
        int refCount = 0;
        const QByteArray refBuffer = ref.instanceBuffer(&refCount);
        using Entry = QQuick3DInstancing::InstanceTableEntry;
        QCOMPARE(refBuffer.size(), qsizetype(refCount * sizeof(Entry)));
        const auto *refEntries = reinterpret_cast<const Entry *>(refBuffer.constData());
        QVector<QVector3D> expected;
        for (int i = 0; i < ranks; ++i) {
            expected.append(node.rankAt(i)->position());
            node.rankAt(i)->set_position({});
        }

        TraceRanksInstances inst;
        layout(inst, node);
        int count = 0;
        inst.instanceBuffer(&count);
        QCOMPARE(count, refCount);
        for (int i = 0; i < ranks; ++i) {
            QCOMPARE(node.rankAt(i)->position(), expected[i]);
            QCOMPARE(inst.instancePosition(i), refEntries[i].getPosition());
            QCOMPARE(inst.instanceScale(i), refEntries[i].getScale());
        }
    }

    void colorsFollowCategories()
    {
        Cluster_Node node;
        fillNode(node, {0, 1, 2, 5}); // rank 5 has no entry (gap in the rank numbers)
        TraceRanksInstances inst;
        layout(inst, node);
        QCOMPARE(colorOf(inst, 0), Probe::stored("#e4e4e4")); // no categories yet

        inst.setCategories(ints({int(Category::Wait), int(Category::Compute), -1, int(Category::Send)}));
        QCOMPARE(colorOf(inst, 0), Probe::stored("#e0b84a"));
        QCOMPARE(colorOf(inst, 1), Probe::stored("#c9ced3"));
        QCOMPARE(colorOf(inst, 2), Probe::stored("#e4e4e4"));
        QCOMPARE(colorOf(inst, 3), Probe::stored("#e4e4e4"));

        inst.setCategories(ints({int(Category::Recv), int(Category::Collective), int(Category::OtherMpi)}));
        QCOMPARE(colorOf(inst, 0), Probe::stored("#d9534f"));
        QCOMPARE(colorOf(inst, 1), Probe::stored("#3b82f6"));
        QCOMPARE(colorOf(inst, 2), Probe::stored("#6b7280"));
    }

    void emphasisScales()
    {
        Cluster_Node node;
        fillNode(node, {0, 1, 2});
        TraceRanksInstances inst;
        layout(inst, node);
        int count = 0;
        inst.instanceBuffer(&count);
        const QVector3D base = inst.instanceScale(0);
        QCOMPARE(inst.instanceScale(1), base);

        inst.setEmphasisRanks(ints({1}));
        inst.instanceBuffer(&count);
        QCOMPARE(inst.instanceScale(0), base);
        QCOMPARE(inst.instanceScale(1), base * 1.25f);
        QCOMPARE(inst.instanceScale(2), base);
    }

    void emphasisMovesToNewRank()
    {
        Cluster_Node node;
        fillNode(node, {0, 1});
        TraceRanksInstances inst;
        layout(inst, node);
        int count = 0;
        inst.instanceBuffer(&count);
        const QVector3D base = inst.instanceScale(0);
        inst.setSelectedRank(0);
        inst.setEmphasisRanks(ints({0}));
        inst.instanceBuffer(&count);
        QCOMPARE(inst.instanceScale(0), base * 1.25f);
        inst.setSelectedRank(1);
        inst.setEmphasisRanks(ints({1}));
        inst.instanceBuffer(&count);
        QCOMPARE(inst.instanceScale(0), base);
        QCOMPARE(inst.instanceScale(1), base * 1.25f);
    }

    void dimsUnrelatedRanks()
    {
        Cluster_Node node;
        fillNode(node, {0, 1, 2});
        TraceRanksInstances inst;
        layout(inst, node);
        const QVariantList waits = ints({int(Category::Wait), int(Category::Wait), int(Category::Wait)});
        inst.setCategories(waits);
        inst.setRelatedRanks(ints({1, 2}));
        inst.setEmphasisRanks(ints({0}));
        // No rank selected: nobody is dimmed.
        QCOMPARE(colorOf(inst, 0), Probe::stored("#e0b84a"));
        QCOMPARE(colorOf(inst, 1), Probe::stored("#e0b84a"));

        inst.setSelectedRank(1);
        inst.setRelatedRanks(ints({1}));
        inst.setEmphasisRanks(ints({1, 0}));
        QCOMPARE(colorOf(inst, 0), Probe::stored("#e0b84a")); // emphasised (selected message)
        QCOMPARE(colorOf(inst, 1), Probe::stored("#e0b84a")); // selected
        QCOMPARE(colorOf(inst, 2), Probe::stored("#f0dca5")); // 50 % towards white
    }
};

QTEST_MAIN(TstTraceRanksInstances)
#include "tst_trace_ranks_instances.moc"
