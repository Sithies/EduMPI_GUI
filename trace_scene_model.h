#pragma once

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

class TraceTimelineModel;

// State of every rank in the cursor window [fromNs, toNs) for the trace 3D / 2D views: the
// activity category per rank, the messages in flight as arrows, the collectives as stars and
// which ranks the selection emphasises. Reads the TraceTimelineModel only (never requests
// detail: the time bar loads the cursor window). Input changes are coalesced: sceneChanged
// comes once per event loop pass; the getters are always up to date.
// Compiled only with EDUMPI_TRACE; QML sees the model as plain QObject*.
class TraceSceneModel : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject *model READ model WRITE setModel NOTIFY modelChanged)
    Q_PROPERTY(qint64 fromNs READ fromNs WRITE setFromNs NOTIFY fromNsChanged)
    Q_PROPERTY(qint64 toNs READ toNs WRITE setToNs NOTIFY toNsChanged)
    Q_PROPERTY(int selectedRank READ selectedRank WRITE setSelectedRank NOTIFY selectedRankChanged)
    // null or {sender, receiver, sendNs} (traceState.selectedMessage).
    Q_PROPERTY(QVariant selectedMessage READ selectedMessage WRITE setSelectedMessage NOTIFY selectedMessageChanged)

    // "exact": activities and messages cover the window; "coarse": window longer than the
    // model's maxDetailWindowNs, categories from the overview pyramid, no arrows / stars;
    // "loading": detail for the window is not there yet, every category -1.
    Q_PROPERTY(QString state READ state NOTIFY sceneChanged)
    // Index = rank: int(trace::Category), -1 = unknown (no row for that rank, or loading).
    Q_PROPERTY(QVariantList categories READ categories NOTIFY sceneChanged)
    // {sender, receiver, bytes, count, highlight, related}: one per message in flight, or one per
    // (sender, receiver) pair when grouped. highlight: is / contains selectedMessage; related:
    // selectedRank < 0 or the arrow touches it.
    Q_PROPERTY(QVariantList arrows READ arrows NOTIFY sceneChanged)
    // More than kMaxArrows messages in flight: arrows are grouped per (sender, receiver).
    Q_PROPERTY(bool grouped READ grouped NOTIFY sceneChanged)
    // When grouped: number of (sender, receiver) pairs in flight, else 0. Of more than kMaxArrows
    // pairs only the kMaxArrows with the most bytes are arrows, plus every pair of the selected
    // rank and the pair of the selected message.
    Q_PROPERTY(int pairCount READ pairCount NOTIFY sceneChanged)
    // {center, members}: per communicator the ranks in a collective call during the window
    // (center = smallest of them); only with at least two members.
    Q_PROPERTY(QVariantList stars READ stars NOTIFY sceneChanged)
    // selectedRank (if >= 0) plus sender and receiver of selectedMessage while it is in flight.
    Q_PROPERTY(QVariantList emphasisRanks READ emphasisRanks NOTIFY sceneChanged)
    // With selectedRank >= 0: that rank and every rank on a related arrow; empty otherwise
    // (nobody is dimmed).
    Q_PROPERTY(QVariantList relatedRanks READ relatedRanks NOTIFY sceneChanged)

public:
    static constexpr int kMaxArrows = 256;

    explicit TraceSceneModel(QObject *parent = nullptr);

    QObject *model() const;
    void setModel(QObject *model);
    qint64 fromNs() const { return m_fromNs; }
    void setFromNs(qint64 ns);
    qint64 toNs() const { return m_toNs; }
    void setToNs(qint64 ns);
    int selectedRank() const { return m_selectedRank; }
    void setSelectedRank(int rank);
    QVariant selectedMessage() const { return m_selectedMessage; }
    void setSelectedMessage(const QVariant &message);

    QString state() const;
    QVariantList categories() const;
    QVariantList arrows() const;
    bool grouped() const;
    int pairCount() const;
    QVariantList stars() const;
    QVariantList emphasisRanks() const;

    // Details of what rank does at fromNs (the bar under t), in the form of the timeline's
    // barClicked (trace::hitDetails); empty if that time is not loaded or the rank is unknown.
    Q_INVOKABLE QVariantMap barAt(int rank) const;
    QVariantList relatedRanks() const;

signals:
    void modelChanged();
    void fromNsChanged();
    void toNsChanged();
    void selectedRankChanged();
    void selectedMessageChanged();
    void sceneChanged();

private:
    void invalidate();
    void ensure() const;
    void compute();
    void emitScene();

    QPointer<TraceTimelineModel> m_model;
    qint64 m_fromNs = 0;
    qint64 m_toNs = 0;
    int m_selectedRank = -1;
    QVariant m_selectedMessage;
    QTimer m_notify; // coalesces sceneChanged

    bool m_dirty = true;
    QString m_state;
    QVariantList m_categories;
    QVariantList m_arrows;
    bool m_grouped = false;
    int m_pairCount = 0;
    QVariantList m_stars;
    QVariantList m_emphasis;
    QVariantList m_related;
};
