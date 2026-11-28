#include <QImage>
#include <QPainter>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <limits>

#include "otf2_fixture.h"
#include "otf2_trace_reader.h"
#include "timeline_builder.h"
#include "trace_aggregator.h"
#include "trace_cursor_controller.h"
#include "trace_time_bar_items.h"
#include "trace_timeline_model.h"

using namespace trace;

namespace {

constexpr qint64 kMs = 1'000'000;
constexpr qint64 kAll = std::numeric_limits<qint64>::max();

std::shared_ptr<TimelineStore> build(const QString &anchor, bool keep = true, qint64 from = 0, qint64 to = kAll,
                                     int levels = 4)
{
    TraceAggregator agg;
    TimelineBuilder builder(agg, from, to, keep, levels);
    TraceMeta meta;
    QString error;
    if (!readOtf2(anchor, builder, &meta, &error)) {
        qWarning("%s", qPrintable(error));
        return {};
    }
    agg.finish(meta.traceLengthNs);
    return builder.finish();
}

// Plain stand-in for the window's traceState (same property names and types).
const char *kStateQml = "import QtQuick\n"
                        "QtObject {\n"
                        "  property real viewStartNs: 0\n"
                        "  property real viewEndNs: 0\n"
                        "  property int selectedRank: -1\n"
                        "  property real cursorNs: 0\n"
                        "  property real stepNs: 10000000\n"
                        "  property bool playing: false\n"
                        "  property int stepsPerSecond: 5\n"
                        "  property var selectedMessage: null\n"
                        "  property var lastBar: null\n"
                        "  property int requests: 0\n"
                        "  property real requestedStart: -1\n"
                        "  property real requestedEnd: -1\n"
                        "  signal viewRequested(real startNs, real endNs)\n"
                        "  onViewRequested: (s, e) => { requests++; requestedStart = s; requestedEnd = e }\n"
                        "}\n";

template <typename Item>
QImage render(Item &item)
{
    QImage img(int(item.width()), int(item.height()), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::white);
    QPainter p(&img);
    item.paint(&p);
    return img;
}

} // namespace

class TstTraceTimeBar : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    QString m_ring4;
    QQmlEngine m_engine;

    std::unique_ptr<QObject> makeState()
    {
        QQmlComponent c(&m_engine);
        c.setData(kStateQml, QUrl());
        std::unique_ptr<QObject> o(c.create());
        if (!o)
            qWarning("%s", qPrintable(c.errorString()));
        return o;
    }

    static double num(QObject *o, const char *name) { return o->property(name).toDouble(); }

private slots:
    void initTestCase()
    {
        QVERIFY(m_dir.isValid());
        QDir(m_dir.path()).mkpath(QStringLiteral("ring4"));
        m_ring4 = writeRing4Otf2(m_dir.filePath(QStringLiteral("ring4")));
        QVERIFY(!m_ring4.isEmpty());
    }

    void stepsAndStopsInTheLastWindow()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        const qint64 len = model.traceLengthNs();
        QVERIFY(len > 0);
        auto state = makeState();
        QVERIFY(state);
        TraceCursorController ctl;
        ctl.setState(state.get());
        ctl.setModel(&model);
        QSignalSpy writes(state.get(), SIGNAL(cursorNsChanged()));
        QSignalSpy windows(&ctl, &TraceCursorController::cursorWindowChanged);
        ctl.stepForward();
        QCOMPARE(num(state.get(), "cursorNs"), 10e6);
        QCOMPARE(writes.count(), 1);
        QCOMPARE(windows.count(), 1);
        QCOMPARE(windows.first().at(1).toLongLong(), 20 * kMs);
        ctl.stepBack();
        ctl.stepBack();
        QCOMPARE(num(state.get(), "cursorNs"), 0.0);
        QVERIFY(ctl.atStart());
        ctl.toEnd();
        QCOMPARE(qint64(num(state.get(), "cursorNs")), len - 10 * kMs);
        QVERIFY(ctl.atEnd());
        ctl.stepForward(); // last window: stays
        QCOMPARE(qint64(num(state.get(), "cursorNs")), len - 10 * kMs);
        // A cursor set to the very end is clamped into the trace, its window cut off.
        ctl.seek(len + 5 * kMs);
        QCOMPARE(qint64(num(state.get(), "cursorNs")), len - 1);
        QCOMPARE(windows.last().at(1).toLongLong(), len);
    }

    void eventJumpsIncludeArrivals()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        auto state = makeState();
        TraceCursorController ctl;
        ctl.setState(state.get());
        ctl.setModel(&model);
        ctl.seek(102 * kMs);
        ctl.nextEvent(); // 400 ms: sends of the ring
        QCOMPARE(num(state.get(), "cursorNs"), 400e6);
        ctl.nextEvent(); // 401 ms
        ctl.nextEvent(); // 402 ms: end of R0's MPI_Recv = arrival of R3's message
        QCOMPARE(num(state.get(), "cursorNs"), 402e6);
        ctl.previousEvent();
        ctl.previousEvent();
        QCOMPARE(num(state.get(), "cursorNs"), 400e6);
        ctl.setEventRank(2);
        ctl.seek(1100 * kMs);
        ctl.nextEvent();
        QCOMPARE(num(state.get(), "cursorNs"), 1200e6);
        QVERIFY(!ctl.waiting());
    }

    void playbackAdvancesAndStopsAtTheEnd()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        const qint64 len = model.traceLengthNs();
        auto state = makeState();
        state->setProperty("stepNs", 100e6);
        state->setProperty("stepsPerSecond", 50);
        TraceCursorController ctl;
        ctl.setState(state.get());
        ctl.setModel(&model);
        ctl.seek(len - 350 * kMs);
        ctl.togglePlay();
        QVERIFY(state->property("playing").toBool());
        QTRY_VERIFY_WITH_TIMEOUT(!state->property("playing").toBool(), 3000);
        QCOMPARE(qint64(num(state.get(), "cursorNs")), len - 50 * kMs); // last window [t, end)
        QVERIFY(ctl.atEnd());
        // Play again at the end: starts over from 0.
        ctl.togglePlay();
        QCOMPARE(num(state.get(), "cursorNs"), 0.0);
        ctl.stop();
        QVERIFY(!state->property("playing").toBool());
    }

    // Windowed mode without a timeline view: playback asks for the next window's detail and
    // waits (waiting = true) until it is there.
    void playbackWaitsForDetail()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4, false), -1, -1, 1000 * kMs});
        QVERIFY(model.windowed());
        auto state = makeState();
        state->setProperty("stepNs", 100e6);
        state->setProperty("stepsPerSecond", 50);
        TraceCursorController ctl;
        ctl.setState(state.get());
        ctl.setModel(&model);
        ctl.setLoadCursorDetail(true);
        QSignalSpy requests(&model, &TraceTimelineModel::detailRequested);
        QTRY_COMPARE(requests.count(), 1); // the cursor window of t = 0, with look ahead
        QCOMPARE(requests.first().at(0).toLongLong(), qint64(0));
        QCOMPARE(requests.first().at(1).toLongLong(), 1000 * kMs);
        ctl.togglePlay();
        QTRY_VERIFY(ctl.waiting());
        QTest::qWait(200);
        QCOMPARE(num(state.get(), "cursorNs"), 0.0); // nothing moves while loading
        // Answer: detail [0, 1000] ms; playback goes on.
        model.addSnapshot({build(m_ring4, true, 0, 1000 * kMs, 0), 0, 1000 * kMs});
        QTRY_VERIFY(num(state.get(), "cursorNs") >= 100e6);
        QTRY_VERIFY(!ctl.coarse() || ctl.waiting());
        ctl.stop();
    }

    // Event jump without loaded data: loads after t, then jumps.
    void eventJumpLoadsFirst()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4, false), -1, -1, 1000 * kMs});
        auto state = makeState();
        TraceCursorController ctl;
        ctl.setState(state.get());
        ctl.setModel(&model);
        ctl.setLoadCursorDetail(true);
        QSignalSpy requests(&model, &TraceTimelineModel::detailRequested);
        QTRY_COMPARE(requests.count(), 1);
        model.addSnapshot({build(m_ring4, true, 0, 990 * kMs, 0), 0, 1000 * kMs});
        ctl.seek(950 * kMs); // [950, 960) covered; next event 1000 ms is not
        ctl.nextEvent();
        QVERIFY(ctl.waiting());
        QTRY_COMPARE(requests.count(), 2);
        QCOMPARE(requests.last().at(0).toLongLong(), 950 * kMs);
        model.addSnapshot({build(m_ring4, true, 950 * kMs, 1950 * kMs, 0), 950 * kMs, 1950 * kMs});
        QTRY_COMPARE(num(state.get(), "cursorNs"), 1000e6);
        QVERIFY(!ctl.waiting());
    }

    void viewFollowsWithPageFlips()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        auto state = makeState();
        state->setProperty("viewStartNs", 0.0);
        state->setProperty("viewEndNs", 500e6);
        TraceCursorController ctl;
        ctl.setState(state.get());
        ctl.setModel(&model);
        ctl.seek(400 * kMs);
        QCOMPARE(state->property("requests").toInt(), 0); // inside
        ctl.seek(495 * kMs);
        QCOMPARE(state->property("requests").toInt(), 1);
        QCOMPARE(num(state.get(), "requestedStart"), 445e6);
        QCOMPARE(num(state.get(), "requestedEnd"), 945e6);
        ctl.setFollowView(false);
        ctl.seek(2000 * kMs);
        QCOMPARE(state->property("requests").toInt(), 1);
    }

    void runStripSeeksAndDragsTheView()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        const qint64 len = model.traceLengthNs();
        TraceRunStripItem strip;
        strip.setModel(&model);
        strip.setWidth(1000);
        strip.setHeight(16);
        strip.setViewStartNs(0);
        strip.setViewEndNs(len / 10);
        QSignalSpy seeks(&strip, &TraceRunStripItem::seekRequested);
        QSignalSpy views(&strip, &TraceRunStripItem::viewMoved);
        strip.pressAt(500);
        QCOMPARE(seeks.count(), 1);
        QVERIFY(qAbs(seeks.first().at(0).toLongLong() - len / 2) <= len / 1000);
        strip.dragTo(600);
        QCOMPARE(seeks.count(), 2);
        strip.release();
        strip.pressAt(50); // inside the view frame [0, 100] px
        QCOMPARE(seeks.count(), 2);
        strip.dragTo(150);
        QCOMPARE(views.count(), 1);
        QVERIFY(qAbs(views.first().at(0).toLongLong() - len / 10) <= len / 1000);
        strip.release();

        strip.setCursorNs(len / 2);
        strip.setCursorWidthNs(len / 20);
        const QImage img = render(strip);
        QCOMPARE(QColor(img.pixel(500, 8)).name(), QStringLiteral("#ff0000"));
    }

    void lupeCountsRanksAndSnapsToEvents()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        TraceLupeItem lupe;
        lupe.setModel(&model);
        lupe.setWidth(1000);
        lupe.setHeight(40);
        lupe.setFromNs(0);
        lupe.setToNs(1000 * kMs); // 1 ms per px
        const QImage plain = render(lupe);
        QVERIFY(lupe.exact());
        // 200 ms: R0 in MPI_Recv (waiting for R3), the others computing: one rank of four in an
        // MPI colour at the bottom, Compute grey on top.
        QVERIFY(QColor(plain.pixel(200, 38)) != QColor(0xc9, 0xce, 0xd3));
        QCOMPARE(QColor(plain.pixel(200, 2)), QColor(0xc9, 0xce, 0xd3));
        // Snap within kSnapPx to the event at 400 ms; far from events: the time itself.
        QCOMPARE(lupe.snappedNsAt(397), 400 * kMs);
        QCOMPARE(lupe.snappedNsAt(250), 250 * kMs);
        QSignalSpy seeks(&lupe, &TraceLupeItem::seekRequested);
        lupe.clickAt(403);
        QCOMPARE(seeks.count(), 1);
        QCOMPARE(seeks.first().at(0).toLongLong(), 402 * kMs);
        // Selected rank: own row on top; the cursor line over it.
        lupe.setSelectedRank(0);
        lupe.setCursorNs(600 * kMs);
        lupe.setCursorWidthNs(50 * kMs);
        const QImage withRank = render(lupe);
        QVERIFY(QColor(withRank.pixel(200, 2)) != QColor(0xc9, 0xce, 0xd3));
        QCOMPARE(QColor(withRank.pixel(600, 20)).name(), QStringLiteral("#ff0000"));
    }

    void runStripZoomsPansAndFramesTheLupe()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        const qint64 len = model.traceLengthNs();
        TraceRunStripItem strip;
        strip.setModel(&model);
        strip.setWidth(1000);
        strip.setHeight(20);
        QCOMPARE(strip.rangeFromNs(), qint64(0));
        QCOMPARE(strip.rangeToNs(), len);
        strip.zoomAt(500, 0.5); // not zoomable: nothing
        QCOMPARE(strip.rangeToNs(), len);
        strip.setZoomable(true);
        strip.zoomAt(500, 0.5);
        QVERIFY(qAbs(strip.rangeFromNs() - len / 4) <= 1);
        QVERIFY(qAbs(strip.rangeToNs() - 3 * len / 4) <= 1);
        strip.panBy(-2000); // far left: clamped at 0
        QCOMPARE(strip.rangeFromNs(), qint64(0));
        // Zoomable: a click seeks on release, a drag pans.
        QSignalSpy seeks(&strip, &TraceRunStripItem::seekRequested);
        strip.pressAt(800);
        QCOMPARE(seeks.count(), 0);
        strip.release();
        QCOMPARE(seeks.count(), 1);
        const qint64 before = strip.rangeFromNs();
        strip.pressAt(800);
        strip.dragTo(700);
        strip.release();
        QCOMPARE(seeks.count(), 1);
        QVERIFY(strip.rangeFromNs() > before);
        // Lupe frame at least kMinLupePx wide, centred.
        strip.setZoomable(false);
        QCOMPARE(strip.rangeToNs(), len);
        strip.setLupeFromNs(len / 2);
        strip.setLupeToNs(len / 2 + len / 10000);
        QVERIFY(strip.lupeX1() - strip.lupeX0() >= TraceRunStripItem::kMinLupePx - 0.01);
        QVERIFY(qAbs((strip.lupeX0() + strip.lupeX1()) / 2 - 500) < 1);
        const QImage img = render(strip);
        QCOMPARE(QColor(img.pixel(int(strip.lupeX0()) + 1, 10)).name(), QStringLiteral("#f59e0b"));
    }

    void lupeDragPansAndMarkerDragSeeks()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        TraceLupeItem lupe;
        lupe.setModel(&model);
        lupe.setWidth(1000);
        lupe.setHeight(40);
        lupe.setFromNs(0);
        lupe.setToNs(1000 * kMs);
        lupe.setCursorNs(500 * kMs);
        lupe.setCursorWidthNs(10 * kMs);
        QSignalSpy seeks(&lupe, &TraceLupeItem::seekRequested);
        QSignalSpy pans(&lupe, &TraceLupeItem::panRequested);
        // Drag on the background: the view moves, t does not.
        lupe.pressAt(200);
        lupe.dragTo(150);
        lupe.release();
        QCOMPARE(seeks.count(), 0);
        QCOMPARE(pans.count(), 1);
        QCOMPARE(pans.first().at(0).toLongLong(), 50 * kMs);
        // Drag the red line: t follows (no snapping).
        lupe.pressAt(501);
        lupe.dragTo(620);
        lupe.release();
        QCOMPARE(pans.count(), 1);
        QVERIFY(seeks.count() >= 1);
        QCOMPARE(seeks.last().at(0).toLongLong(), 620 * kMs);
        // A click without movement seeks (snapped).
        lupe.pressAt(397);
        lupe.release();
        QCOMPARE(seeks.last().at(0).toLongLong(), 400 * kMs);
    }

    // The magnifier centres t, can be moved away without moving t and comes back on a step.
    void lupeCentresAndComesBack()
    {
        qmlRegisterType<TraceCursorController>("GUI_Cluster", 1, 0, "TraceCursorController");
        qmlRegisterType<TraceRunStripItem>("GUI_Cluster", 1, 0, "TraceRunStripItem");
        qmlRegisterType<TraceLupeItem>("GUI_Cluster", 1, 0, "TraceLupeItem");
        const QString qmlFile = QFINDTESTDATA("../TraceTimeBar.qml");
        QVERIFY(!qmlFile.isEmpty());
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        auto state = makeState();
        state->setProperty("cursorNs", 1000e6);
        QQmlEngine engine;
        engine.rootContext()->setContextProperty(QStringLiteral("tlModel"), &model);
        engine.rootContext()->setContextProperty(QStringLiteral("tlState"), state.get());
        QQmlComponent c(&engine);
        c.setData("import QtQuick\nTraceTimeBar { width: 1440; height: 150; model: tlModel; traceState: tlState }\n",
                  QUrl::fromLocalFile(QFileInfo(qmlFile).absolutePath() + QStringLiteral("/__lupe_test.qml")));
        std::unique_ptr<QObject> obj(c.create());
        QVERIFY2(obj, qPrintable(c.errorString()));
        auto *lupe = obj->findChild<TraceLupeItem *>();
        QVERIFY(lupe);
        // 40 steps of 10 ms centred on [1000, 1010) ms.
        QCOMPARE(lupe->fromNs(), 805 * kMs);
        QCOMPARE(lupe->toNs(), 1205 * kMs);
        emit lupe->panRequested(-300 * kMs);
        QCOMPARE(lupe->fromNs(), 505 * kMs);
        QCOMPARE(state->property("cursorNs").toDouble(), 1000e6); // t stays
        QVERIFY(!obj->property("lupeCentered").toBool());
        auto *ctl = obj->property("controller").value<TraceCursorController *>();
        ctl->stepForward();
        QVERIFY(obj->property("lupeCentered").toBool());
        QCOMPARE(lupe->fromNs(), 815 * kMs);
    }

    // Partly loaded range: exact where the detail window reaches, the rest veiled (pyramid).
    void lupeIsExactWhereLoaded()
    {
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4, false), -1, -1, 1000 * kMs});
        QVERIFY(model.requestDetail(0, 500 * kMs));
        model.addSnapshot({build(m_ring4, true, 0, 500 * kMs, 0), 0, 500 * kMs});
        QVERIFY(model.covers(0, 500 * kMs));
        TraceLupeItem lupe;
        lupe.setModel(&model);
        lupe.setWidth(1000);
        lupe.setHeight(40);
        lupe.setFromNs(0);
        lupe.setToNs(1000 * kMs);
        const QImage img = render(lupe);
        QVERIFY(!lupe.exact());
        // 200 ms (loaded): R0 waits, exact bottom colour, plain Compute grey on top.
        QCOMPARE(QColor(img.pixel(200, 2)), QColor(0xc9, 0xce, 0xd3));
        QVERIFY(QColor(img.pixel(200, 38)) != QColor(0xc9, 0xce, 0xd3));
        // 800 ms (not loaded): veiled, lighter than plain grey.
        QVERIFY(QColor(img.pixel(800, 2)).lightness() > QColor(0xc9, 0xce, 0xd3).lightness());
    }

    // The real TraceTimeBar.qml builds and its buttons drive the shared state.
    void timeBarQmlLoads()
    {
        const QString qmlFile = QFINDTESTDATA("../TraceTimeBar.qml");
        QVERIFY2(!qmlFile.isEmpty(), "TraceTimeBar.qml not found");
        qmlRegisterType<TraceCursorController>("GUI_Cluster", 1, 0, "TraceCursorController");
        qmlRegisterType<TraceRunStripItem>("GUI_Cluster", 1, 0, "TraceRunStripItem");
        qmlRegisterType<TraceLupeItem>("GUI_Cluster", 1, 0, "TraceLupeItem");
        TraceTimelineModel model;
        model.addSnapshot({build(m_ring4)});
        auto state = makeState();
        QQmlEngine engine;
        engine.rootContext()->setContextProperty(QStringLiteral("tlModel"), &model);
        engine.rootContext()->setContextProperty(QStringLiteral("tlState"), state.get());
        QQmlComponent c(&engine);
        c.setData("import QtQuick\nTraceTimeBar { width: 1440; height: barHeight; model: tlModel; traceState: tlState }\n",
                  QUrl::fromLocalFile(QFileInfo(qmlFile).absolutePath() + QStringLiteral("/__time_bar_test.qml")));
        std::unique_ptr<QObject> obj(c.create());
        QVERIFY2(obj, qPrintable(c.errorString()));
        QQuickWindow win;
        win.resize(1440, 180);
        auto *rootItem = qobject_cast<QQuickItem *>(obj.get());
        rootItem->setParentItem(win.contentItem());
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        auto *ctl = obj->property("controller").value<TraceCursorController *>();
        QVERIFY(ctl);
        QCOMPARE(ctl->state(), state.get());
        QTest::keyClick(&win, Qt::Key_Right);
        QCOMPARE(num(state.get(), "cursorNs"), 10e6);
        QTest::keyClick(&win, Qt::Key_Right, Qt::ShiftModifier);
        QCOMPARE(num(state.get(), "cursorNs"), 100e6);
        QTest::keyClick(&win, Qt::Key_Space);
        QVERIFY(state->property("playing").toBool());
        QTest::keyClick(&win, Qt::Key_Space);
        QVERIFY(!state->property("playing").toBool());
        auto *lupe = rootItem->findChild<TraceLupeItem *>();
        QVERIFY(lupe);
        QVERIFY(lupe->fromNs() <= 100 * kMs && lupe->toNs() > 100 * kMs);
        QCOMPARE(lupe->fromNs(), qint64(0)); // centred range clamped at the start
        QCOMPARE(lupe->toNs() - lupe->fromNs(), 400 * kMs); // 40 steps of 10 ms
        const QImage shot = win.grabWindow();
        QVERIFY(shot.width() > 0);
        // TIMEBAR_SNAPSHOT=<file.png>: save the rendered bar (for looking at the design).
        if (qEnvironmentVariableIsSet("TIMEBAR_SNAPSHOT"))
            shot.save(qEnvironmentVariable("TIMEBAR_SNAPSHOT"));
    }
};

QTEST_MAIN(TstTraceTimeBar)
#include "tst_trace_time_bar.moc"
