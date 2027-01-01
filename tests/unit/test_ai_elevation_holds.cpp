// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// AiElevationHolds: the elevated helper the AI chat and the Workflows engine share. Two holders:
// releasing one never stops the helper the other still uses; only the last release shuts it
// down, and not while an elevated task through it still runs. The helper is a stand-in that
// counts what it was asked; no helper process starts and no UAC prompt shows.

#include "sak/ai/tools/ai_elevation_holds.h"

#include <QtTest/QtTest>

#include <memory>

using namespace sak::ai;

namespace {

class FakeHelper final : public IAiElevationHelper {
public:
    bool start() override {
        ++starts;
        running = start_granted;
        return start_granted;
    }
    bool refresh() override {
        ++refreshes;
        return running;
    }
    void shutdown() override {
        ++shutdowns;
        running = false;
    }

    bool start_granted{true};
    bool running{false};
    int starts{0};
    int refreshes{0};
    int shutdowns{0};
};

struct Fixture {
    std::shared_ptr<FakeHelper> helper = std::make_shared<FakeHelper>();
    std::shared_ptr<AiElevationHolds> holds = AiElevationHolds::create(helper);
};

}  // namespace

class TestAiElevationHolds : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void releasingOneHolderKeepsTheHelperForTheOther() {
        Fixture fixture;
        const auto chat = fixture.holds->newHold();
        const auto flow = fixture.holds->newHold();
        QVERIFY(chat->acquire());
        QVERIFY(flow->acquire());
        QCOMPARE(fixture.holds->holderCount(), 2);
        chat->release();
        QCOMPARE(fixture.helper->shutdowns, 0);
        QVERIFY(fixture.helper->running);
        QVERIFY(flow->refresh());
        flow->release();
        QCOMPARE(fixture.helper->shutdowns, 1);
        QCOMPARE(fixture.holds->holderCount(), 0);
    }

    void lastReleaseWaitsForARunningTask() {
        Fixture fixture;
        const auto session = fixture.holds->newHold();
        QVERIFY(session->acquire());
        {
            const auto task = fixture.holds->beginTask();
            session->release();
            QCOMPARE(fixture.helper->shutdowns, 0);
            QVERIFY(fixture.holds->helperShutdownPending());
        }
        QCOMPARE(fixture.helper->shutdowns, 1);
        QVERIFY(!fixture.holds->helperShutdownPending());
    }

    void aTaskWithoutAnyHoldNeverStopsTheHelper() {
        Fixture fixture;
        { const auto task = fixture.holds->beginTask(); }
        QCOMPARE(fixture.helper->shutdowns, 0);
    }

    void aNewHolderCancelsAPendingShutdown() {
        Fixture fixture;
        const auto first = fixture.holds->newHold();
        QVERIFY(first->acquire());
        auto task = fixture.holds->beginTask();
        first->release();
        QVERIFY(fixture.holds->helperShutdownPending());
        const auto second = fixture.holds->newHold();
        QVERIFY(second->acquire());
        task.reset();
        QCOMPARE(fixture.helper->shutdowns, 0);
        second->release();
        QCOMPARE(fixture.helper->shutdowns, 1);
    }

    void eachHoldReleasesOnceAndOnDestruction() {
        Fixture fixture;
        auto kept = fixture.holds->newHold();
        QVERIFY(kept->acquire());
        {
            const auto dropped = fixture.holds->newHold();
            QVERIFY(dropped->acquire());
            dropped->release();
            dropped->release();
        }
        QCOMPARE(fixture.holds->holderCount(), 1);
        QCOMPARE(fixture.helper->shutdowns, 0);
        kept.reset();
        QCOMPARE(fixture.helper->shutdowns, 1);
    }

    void aRefusedStartGrantsNoHold() {
        Fixture fixture;
        fixture.helper->start_granted = false;
        const auto hold = fixture.holds->newHold();
        QVERIFY(!hold->acquire());
        QVERIFY(!hold->refresh());
        hold->release();
        QCOMPARE(fixture.holds->holderCount(), 0);
        QCOMPARE(fixture.helper->shutdowns, 0);
    }

    void noHelperIsRefused() { QVERIFY(AiElevationHolds::create(nullptr) == nullptr); }
};

QTEST_GUILESS_MAIN(TestAiElevationHolds)
#include "test_ai_elevation_holds.moc"
