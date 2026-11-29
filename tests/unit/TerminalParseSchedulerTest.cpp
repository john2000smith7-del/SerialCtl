#include "TerminalParseScheduler.h"

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#define Check(condition) do { if (!(condition)) { std::cerr << "FAIL line " << __LINE__ << ": " << #condition << "\n"; std::exit(1); } } while (false)

using namespace serialctl;
using namespace std::chrono_literals;

static void CheckPublishOrder() {
    std::mutex mutex;
    std::condition_variable changed;
    bool firstEntered = false;
    bool releaseFirst = false;
    bool otherPublished = false;
    std::vector<std::uint64_t> published;
    TerminalParseScheduler scheduler(2);
    const auto terminal = scheduler.Create(1, TerminalModel(59, 24));
    const auto other = scheduler.Create(2, TerminalModel(80, 24));
    scheduler.SetPublish([&](std::unique_ptr<TerminalParseScheduler::Update> update) {
        std::unique_lock<std::mutex> lock(mutex);
        if (update->context == other) {
            otherPublished = true;
        } else {
            const auto sequence = update->sequence;
            if (sequence == 1) {
                firstEntered = true;
                changed.notify_all();
                Check(changed.wait_for(lock, 10s, [&] { return releaseFirst; }));
            }
            TerminalParseScheduler::StageCoalescedUpdate(terminal, std::move(update));
            published.push_back(sequence);
        }
        changed.notify_all();
    });

    Check(scheduler.EnqueueText(terminal, L"old geometry", L""));
    {
        std::unique_lock<std::mutex> lock(mutex);
        Check(changed.wait_for(lock, 5s, [&] { return firstEntered; }));
    }
    const auto resize = scheduler.Resize(terminal, 60, 24, true);
    Check(resize == 2);
    // If resize incorrectly made this context ready, the one free worker
    // must publish it before reaching the other context in the FIFO.
    Check(scheduler.EnqueueText(other, L"independent", L""));
    bool resizedEarly = false;
    {
        std::unique_lock<std::mutex> lock(mutex);
        Check(changed.wait_for(lock, 5s, [&] { return otherPublished; }));
        resizedEarly = !published.empty();
        releaseFirst = true;
        changed.notify_all();
        Check(changed.wait_for(lock, 5s, [&] { return published.size() == 2; }));
    }
    scheduler.Stop();
    const auto result = TerminalParseScheduler::TakeCoalescedUpdate(terminal);
    Check(result && result->snapshot);
    std::cout << "publish_order=" << published[0] << ',' << published[1]
              << " resize_before_release=" << resizedEarly
              << " event_sequence=" << result->sequence
              << " snapshot_sequence=" << result->snapshotSequence
              << " columns=" << result->snapshot->Columns() << '\n';
    Check(!resizedEarly && published[0] == 1 && published[1] == resize);
    Check(result->sequence == resize && result->snapshotSequence == resize &&
          result->snapshot->Columns() == 60);
}

int main() {
    CheckPublishOrder();
    TerminalParseScheduler scheduler(2);
    std::mutex mutex;
    std::condition_variable changed;
    std::map<std::uint64_t, std::unique_ptr<TerminalParseScheduler::Update>> latest;
    scheduler.SetPublish([&](std::unique_ptr<TerminalParseScheduler::Update> update) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            latest[update->sessionId] = std::move(update);
        }
        changed.notify_all();
    });
    auto first = scheduler.Create(1, TerminalModel(80, 24));
    auto second = scheduler.Create(2, TerminalModel(80, 24));
    std::wstring expectedFirst, expectedSecond;
    size_t acceptedBytes = 0;
    for (int i = 0; i < 100; ++i) {
        const auto line = std::to_string(i) + "\r\n";
        Check(scheduler.Enqueue(first, Bytes(line.begin(), line.end()), CP_UTF8, L""));
        const std::string colored = "\x1b[3" + std::to_string(i % 8) + "mB" + std::to_string(i) + "\x1b[0m\r\n";
        Check(scheduler.Enqueue(second, Bytes(colored.begin(), colored.end()), CP_UTF8, L""));
        expectedFirst += std::to_wstring(i) + L"\r\n";
        expectedSecond += L"B" + std::to_wstring(i) + L"\r\n";
        acceptedBytes += line.size() + colored.size();
    }
    // PlainText strips the final CRLF (and the empty screen rows below it).
    expectedFirst.resize(expectedFirst.size() - 2);
    expectedSecond.resize(expectedSecond.size() - 2);
    {
        std::unique_lock<std::mutex> lock(mutex);
        Check(changed.wait_for(lock, std::chrono::seconds(10), [&] {
            return latest.count(1) && latest.count(2) && latest[1]->sequence == 100 && latest[2]->sequence == 100;
        }));
        const auto firstText = latest[1]->snapshot->PlainText(false);
        const auto secondText = latest[2]->snapshot->PlainText(false);
        Check(firstText == expectedFirst);
        Check(secondText == expectedSecond);
    }
    const auto burst = scheduler.Stats();
    Check(burst.decodedBytes == acceptedBytes && burst.pendingBytes == 0 && burst.overflowEvents == 0);
    std::cout << "sessions=2 input_items=200 ordered_lines_per_session=100 decoded_bytes=" << burst.decodedBytes
              << " parse_high_water_bytes=" << burst.highWaterBytes << " pending_bytes=" << burst.pendingBytes
              << " updates=" << burst.updates << " overflow_events=" << burst.overflowEvents << '\n';

    Check(scheduler.EnqueueText(first, L"PRE_CLEAR", L""));
    const auto screenClear = scheduler.Clear(first, TerminalParseScheduler::ClearMode::Screen);
    Check(screenClear > 101);
    Check(scheduler.EnqueueText(first, L"POST_CLEAR", L""));
    {
        std::unique_lock<std::mutex> lock(mutex);
        Check(changed.wait_for(lock, std::chrono::seconds(5), [&] {
            return latest[1]->sequence > screenClear;
        }));
        const auto& model = *latest[1]->snapshot;
        const auto text = model.PlainText(false);
        Check(model.HistorySize() > 0 && text.find(L"0\r\n1\r\n") == 0);
        Check(text.find(L"PRE_CLEAR") == std::wstring::npos);
        Check(model.ScreenText(1000).find(L"POST_CLEAR") == 0);
        Check(latest[2]->snapshot->PlainText(false) == expectedSecond);
    }
    const auto clearSequence = scheduler.Clear(first);
    Check(clearSequence > 100);
    Check(scheduler.EnqueueText(first, L"after clear\r\n", L"", false, L"input status"));
    {
        std::unique_lock<std::mutex> lock(mutex);
        Check(changed.wait_for(lock, std::chrono::seconds(5), [&] {
            return latest.count(1) && latest[1]->sequence > clearSequence;
        }));
        Check(latest[1]->snapshot->PlainText(false).find(L"after clear") != std::wstring::npos);
        Check(latest[1]->snapshot->PlainText(false).find(L"98") == std::wstring::npos);
        Check(latest[1]->logEntries.size() == 2 && !latest[1]->logEntries[0].first &&
              latest[1]->logEntries[1].first && latest[1]->logEntries[1].second == L"input status");
    }

    const auto resizeSequence = scheduler.Resize(first, 132, 43, false);
    {
        std::unique_lock<std::mutex> lock(mutex);
        Check(changed.wait_for(lock, std::chrono::seconds(5), [&] {
            return latest.count(1) && latest[1]->sequence >= resizeSequence;
        }));
        Check(latest[1]->snapshot->Columns() == 132 && latest[1]->snapshot->Rows() == 43 &&
              !latest[1]->snapshot->LineWrapView());
    }

    // A hidden-tab batch advances event delivery without supplying a new grid.
    // It must not let an earlier snapshot claim the later resize sequence.
    auto stale = std::make_unique<TerminalParseScheduler::Update>();
    stale->sequence = stale->snapshotSequence = 1;
    stale->snapshot = std::make_unique<TerminalModel>(59, 24);
    Check(TerminalParseScheduler::StageCoalescedUpdate(first, std::move(stale)));
    auto hidden = std::make_unique<TerminalParseScheduler::Update>();
    hidden->sequence = 2;
    Check(!TerminalParseScheduler::StageCoalescedUpdate(first, std::move(hidden)));
    const auto combined = TerminalParseScheduler::TakeCoalescedUpdate(first);
    Check(combined && combined->sequence == 2 && combined->snapshotSequence == 1 &&
          combined->snapshot->Columns() == 59);

    // Compare grid versions, not event versions, when merging snapshots.
    auto latestEvents = std::make_unique<TerminalParseScheduler::Update>();
    latestEvents->sequence = 4;
    latestEvents->snapshotSequence = 1;
    latestEvents->snapshot = std::make_unique<TerminalModel>(59, 24);
    Check(TerminalParseScheduler::StageCoalescedUpdate(first, std::move(latestEvents)));
    auto newerGrid = std::make_unique<TerminalParseScheduler::Update>();
    newerGrid->sequence = newerGrid->snapshotSequence = 2;
    newerGrid->snapshot = std::make_unique<TerminalModel>(60, 24);
    Check(!TerminalParseScheduler::StageCoalescedUpdate(first, std::move(newerGrid)));
    auto lateOldGrid = std::make_unique<TerminalParseScheduler::Update>();
    lateOldGrid->sequence = 3;
    lateOldGrid->snapshotSequence = 1;
    lateOldGrid->snapshot = std::make_unique<TerminalModel>(59, 24);
    Check(!TerminalParseScheduler::StageCoalescedUpdate(first, std::move(lateOldGrid)));
    const auto latestGrid = TerminalParseScheduler::TakeCoalescedUpdate(first);
    Check(latestGrid && latestGrid->snapshot && latestGrid->sequence == 4 &&
          latestGrid->snapshotSequence == 2 && latestGrid->snapshot->Columns() == 60);

    Check(!scheduler.Enqueue(first, Bytes(4 * 1024 * 1024 + 1, 'x'), CP_UTF8, L""));
    Check(scheduler.Stats().overflowEvents == 1);
    scheduler.Cancel(second);
    Check(!scheduler.Enqueue(second, {'x'}, CP_UTF8, L""));
    scheduler.Stop();
    Check(scheduler.Stats().pendingBytes == 0);
    std::cout << "Terminal parse scheduler tests passed\n";
    return 0;
}
