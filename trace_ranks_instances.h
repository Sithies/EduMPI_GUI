#pragma once

#include <QByteArray>
#include <QQuick3DInstancing>
#include <QSet>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class Cluster_Node;

// Rank cubes of one node in the trace 3D view, coloured by what each rank does in the cursor
// window (TraceSceneModel::categories, index = rank). Layout properties and positions are the
// same as Ranks_Instances (formula copied, ranks_instances.cpp stays as it is), including
// Cluster_Rank::set_position for the arrows. With selectedRank >= 0 ranks outside relatedRanks
// and emphasisRanks are lightened 50 % towards white; emphasisRanks are drawn 1.25 × larger.
// Compiled only with EDUMPI_TRACE.
class TraceRanksInstances : public QQuick3DInstancing
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(int instanceCount READ instanceCount WRITE setInstanceCount NOTIFY instanceCountChanged)
    Q_PROPERTY(int outerCubeLength READ outerCubeLength WRITE setOuterCubeLength NOTIFY outerCubeLengthChanged)
    Q_PROPERTY(int innerCubeCount READ innerCubeCount WRITE setInnerCubeCount NOTIFY innerCubeCountChanged)
    Q_PROPERTY(double innerCubeSpacing READ innerCubeSpacing WRITE setInnerCubeSpacing NOTIFY innerCubeSpacingChanged)
    Q_PROPERTY(int rowsColumns READ rowsColumns WRITE setRowsColumns NOTIFY rowsColumnsChanged)
    Q_PROPERTY(double innerCubeScale READ innerCubeScale WRITE setInnerCubeScale NOTIFY innerCubeScaleChanged)
    Q_PROPERTY(Cluster_Node *instanceRanks READ instanceRanks WRITE setInstanceRanks NOTIFY instanceRanksChanged)
    Q_PROPERTY(QVariantList categories READ categories WRITE setCategories NOTIFY categoriesChanged)
    Q_PROPERTY(QVariantList emphasisRanks READ emphasisRanks WRITE setEmphasisRanks NOTIFY emphasisRanksChanged)
    Q_PROPERTY(QVariantList relatedRanks READ relatedRanks WRITE setRelatedRanks NOTIFY relatedRanksChanged)
    Q_PROPERTY(int selectedRank READ selectedRank WRITE setSelectedRank NOTIFY selectedRankChanged)

public:
    static constexpr float kEmphasisScale = 1.25f;

    explicit TraceRanksInstances(QQuick3DObject *parent = nullptr);

    int instanceCount() const { return m_instanceCount; }
    void setInstanceCount(int count);
    int outerCubeLength() const { return m_outerCubeLength; }
    void setOuterCubeLength(int length);
    int innerCubeCount() const { return m_innerCubeCount; }
    void setInnerCubeCount(int count);
    double innerCubeSpacing() const { return m_innerCubeSpacing; }
    void setInnerCubeSpacing(double spacing);
    int rowsColumns() const { return m_rowsColumns; }
    void setRowsColumns(int rowsColumns);
    double innerCubeScale() const { return m_innerCubeScale; }
    void setInnerCubeScale(double scale);
    Cluster_Node *instanceRanks() const { return m_instanceRanks; }
    void setInstanceRanks(Cluster_Node *node);
    QVariantList categories() const { return m_categories; }
    void setCategories(const QVariantList &categories);
    QVariantList emphasisRanks() const { return m_emphasisList; }
    void setEmphasisRanks(const QVariantList &ranks);
    QVariantList relatedRanks() const { return m_relatedList; }
    void setRelatedRanks(const QVariantList &ranks);
    int selectedRank() const { return m_selectedRank; }
    void setSelectedRank(int rank);

signals:
    void instanceCountChanged();
    void outerCubeLengthChanged();
    void innerCubeCountChanged();
    void innerCubeSpacingChanged();
    void rowsColumnsChanged();
    void innerCubeScaleChanged();
    void instanceRanksChanged();
    void categoriesChanged();
    void emphasisRanksChanged();
    void relatedRanksChanged();
    void selectedRankChanged();

protected:
    QByteArray getInstanceBuffer(int *instanceCount) override;

private:
    QColor colorOf(int rank) const;

    int m_instanceCount = 0;
    int m_outerCubeLength = 0;
    int m_innerCubeCount = 0;
    double m_innerCubeSpacing = 0.0;
    int m_rowsColumns = 0;
    double m_innerCubeScale = 0.0;
    Cluster_Node *m_instanceRanks = nullptr;
    QVariantList m_categories;
    QVariantList m_emphasisList;
    QSet<int> m_emphasis;
    QVariantList m_relatedList;
    QSet<int> m_related;
    int m_selectedRank = -1;
    QByteArray m_instanceData;
};
