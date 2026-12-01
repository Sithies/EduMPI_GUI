#include "trace_ranks_instances.h"

#include <QColor>
#include <QVector3D>
#include <QVector4D>

#include <algorithm>
#include <cmath>

#include "cluster_node.h"
#include "cluster_rank.h"
#include "timeline_store.h"

namespace {

// Colours of the timeline legend, indexed by int(trace::Category).
static_assert(int(trace::Category::Compute) == 0 && int(trace::Category::Send) == 1
                  && int(trace::Category::Recv) == 2 && int(trace::Category::Collective) == 3
                  && int(trace::Category::OtherMpi) == 4 && int(trace::Category::Wait) == 5,
              "colour table follows trace::Category");
const QColor kCategoryColors[trace::kCategoryCount] = {
    QColor(0xc9, 0xce, 0xd3), // Compute
    QColor(0x4c, 0xaf, 0x50), // Send
    QColor(0xd9, 0x53, 0x4f), // Recv
    QColor(0x3b, 0x82, 0xf6), // Collective
    QColor(0x6b, 0x72, 0x80), // OtherMpi
    QColor(0xe0, 0xb8, 0x4a), // Wait
};
const QColor kUnknown(0xe4, 0xe4, 0xe4);

QColor lighten(const QColor &c)
{
    return QColor(qRound((c.red() + 255) / 2.0), qRound((c.green() + 255) / 2.0), qRound((c.blue() + 255) / 2.0));
}

QSet<int> toSet(const QVariantList &list)
{
    QSet<int> out;
    for (const QVariant &v : list)
        out.insert(v.toInt());
    return out;
}

} // namespace

TraceRanksInstances::TraceRanksInstances(QQuick3DObject *parent)
    : QQuick3DInstancing(parent)
{
}

void TraceRanksInstances::setInstanceCount(int count)
{
    m_instanceCount = count;
    emit instanceCountChanged();
    markDirty();
}

void TraceRanksInstances::setOuterCubeLength(int length)
{
    m_outerCubeLength = length;
    emit outerCubeLengthChanged();
    markDirty();
}

void TraceRanksInstances::setInnerCubeCount(int count)
{
    m_innerCubeCount = count;
    emit innerCubeCountChanged();
    markDirty();
}

void TraceRanksInstances::setInnerCubeSpacing(double spacing)
{
    m_innerCubeSpacing = spacing;
    emit innerCubeSpacingChanged();
    markDirty();
}

void TraceRanksInstances::setRowsColumns(int rowsColumns)
{
    m_rowsColumns = rowsColumns;
    emit rowsColumnsChanged();
    markDirty();
}

void TraceRanksInstances::setInnerCubeScale(double scale)
{
    m_innerCubeScale = scale;
    emit innerCubeScaleChanged();
    markDirty();
}

void TraceRanksInstances::setInstanceRanks(Cluster_Node *node)
{
    m_instanceRanks = node;
    emit instanceRanksChanged();
    markDirty();
}

void TraceRanksInstances::setCategories(const QVariantList &categories)
{
    m_categories = categories;
    emit categoriesChanged();
    markDirty();
}

void TraceRanksInstances::setEmphasisRanks(const QVariantList &ranks)
{
    m_emphasisList = ranks;
    m_emphasis = toSet(ranks);
    emit emphasisRanksChanged();
    markDirty();
}

void TraceRanksInstances::setRelatedRanks(const QVariantList &ranks)
{
    m_relatedList = ranks;
    m_related = toSet(ranks);
    emit relatedRanksChanged();
    markDirty();
}

void TraceRanksInstances::setSelectedRank(int rank)
{
    m_selectedRank = std::max(rank, -1);
    emit selectedRankChanged();
    markDirty();
}

QColor TraceRanksInstances::colorOf(int rank) const
{
    QColor c = kUnknown;
    if (rank >= 0 && rank < m_categories.size()) {
        const int cat = m_categories[rank].toInt();
        if (cat >= 0 && cat < trace::kCategoryCount)
            c = kCategoryColors[cat];
    }
    if (m_selectedRank >= 0 && !m_related.contains(rank) && !m_emphasis.contains(rank))
        c = lighten(c);
    return c;
}

QByteArray TraceRanksInstances::getInstanceBuffer(int *instanceCount)
{
    setDepthSortingEnabled(true);
    m_instanceData.resize(0);

    const int n = m_instanceRanks && m_rowsColumns > 0 ? std::min(m_instanceCount, m_instanceRanks->count()) : 0;
    for (int i = 0; i < n; ++i) {
        // Same formula as Ranks_Instances::getInstanceBuffer (integer divisions included).
        float x = (i % m_rowsColumns) * (m_outerCubeLength / m_rowsColumns + m_innerCubeSpacing)
                - m_outerCubeLength / 2 + m_outerCubeLength / (2 * m_rowsColumns);
        float y = int(floor(i / m_rowsColumns)) % m_rowsColumns * (m_outerCubeLength / m_rowsColumns + m_innerCubeSpacing)
                - m_outerCubeLength / 2 + m_outerCubeLength / (2 * m_rowsColumns);
        float z = floor(i / (m_rowsColumns * m_rowsColumns)) * (-m_outerCubeLength / m_rowsColumns)
                + m_outerCubeLength / 2 - m_outerCubeLength / (m_rowsColumns * 2) - m_innerCubeSpacing;

        Cluster_Rank *rank = m_instanceRanks->rankAt(i);
        rank->set_position({x, y, z});

        const int id = rank->getId();
        const float scale = float(m_innerCubeScale) * (m_emphasis.contains(id) ? kEmphasisScale : 1.0f);
        const float index = i;
        const auto entry = calculateTableEntry({x, y, z}, {scale, scale, scale}, {}, colorOf(id), {index, 0, 0, 0});
        m_instanceData.append(reinterpret_cast<const char *>(&entry), sizeof(entry));
    }
    if (instanceCount)
        *instanceCount = n;
    return m_instanceData;
}
