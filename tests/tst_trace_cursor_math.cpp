#include <QTest>

#include "cursor_math.h"

using namespace trace;

class TestCursorMath : public QObject
{
    Q_OBJECT

private slots:
    void clampAndWindow()
    {
        QCOMPARE(clampCursor(-5, 100), qint64(0));
        QCOMPARE(clampCursor(100, 100), qint64(99));
        QCOMPARE(clampCursor(7, 0), qint64(0));
        QCOMPARE(cursorWindow(10, 20, 100), (NsRange{10, 30}));
        // Cut off at the trace end: [t, end).
        QCOMPARE(cursorWindow(90, 20, 100), (NsRange{90, 100}));
        QCOMPARE(cursorWindow(150, 20, 100), (NsRange{99, 100}));
        QCOMPARE(cursorWindow(5, 0, 100), (NsRange{5, 6}));
    }

    void stepsStopInTheLastWindow()
    {
        QVERIFY(!isLastWindow(70, 20, 100));
        QVERIFY(isLastWindow(80, 20, 100)); // [80, 100) reaches the end
        QVERIFY(isLastWindow(95, 20, 100));
        QCOMPARE(stepForward(70, 20, 100), qint64(90));
        QCOMPARE(stepForward(80, 20, 100), qint64(80));
        QCOMPARE(stepForward(90, 20, 100), qint64(90));
        QCOMPARE(stepBack(15, 20), qint64(0));
        QCOMPARE(stepBack(55, 20), qint64(35));
        QCOMPARE(lastWindowStart(20, 100), qint64(80));
        QCOMPARE(lastWindowStart(500, 100), qint64(0));
        // No overflow near the qint64 limit.
        const qint64 big = std::numeric_limits<qint64>::max();
        QVERIFY(isLastWindow(big - 10, big, big));
    }

    void followViewFlipsPages()
    {
        // Inside: unchanged.
        QCOMPARE(followView(100, 200, 120, 10, 1000), (NsRange{100, 200}));
        QCOMPARE(followView(100, 200, 190, 10, 1000), (NsRange{100, 200}));
        // Leaves to the right: t at 10 % of the view.
        QCOMPARE(followView(100, 200, 195, 10, 1000), (NsRange{185, 285}));
        // Leaves to the left.
        QCOMPARE(followView(100, 200, 50, 10, 1000), (NsRange{40, 140}));
        // Clamped at both ends of the trace.
        QCOMPARE(followView(100, 200, 5, 10, 1000), (NsRange{0, 100}));
        QCOMPARE(followView(100, 200, 990, 10, 1000), (NsRange{900, 1000}));
        // Window wider than the view: the view starts at t.
        QCOMPARE(followView(100, 200, 300, 500, 1000), (NsRange{300, 400}));
        // Long window with a lead that would push its end out: end kept visible.
        QCOMPARE(followView(0, 100, 300, 95, 1000), (NsRange{295, 395}));
    }

    void lupeAroundTheCursor()
    {
        QCOMPARE(lupeRange(100000, 1000, 10000000, 10, 30), (NsRange{90000, 130000}));
        QCOMPARE(lupeRange(5000, 1000, 10000000, 10, 30), (NsRange{0, 40000}));
        QCOMPARE(lupeRange(9999000, 1000, 10000000, 10, 30), (NsRange{9960000, 10000000}));
        // Shorter trace than the range: starts at 0.
        QCOMPARE(lupeRange(5000, 1000, 20000, 10, 30), (NsRange{0, 40000}));
        // At least 1 µs.
        QCOMPARE(lupeRange(5000, 1, 100000, 1, 1), (NsRange{4999, 5999}));
    }

    void prefetchForPlayback()
    {
        QCOMPARE(prefetchRange(100, 10, 100000, 500), (NsRange{100, 600}));
        QCOMPARE(prefetchRange(100, 10, 100000, 0), (NsRange{100, 10100}));
        QCOMPARE(prefetchRange(99900, 10, 100000, 500), (NsRange{99900, 100000}));
        QCOMPARE(prefetchRange(100, 1000, 100000, 500), (NsRange{100, 1100}));
    }
};

QTEST_GUILESS_MAIN(TestCursorMath)
#include "tst_trace_cursor_math.moc"
