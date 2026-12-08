#include "../src/media/playbackhealth.h"
#include <iostream>
#include <cstdlib>
using Mucke::MediaPrivate::PlaybackHealth;
using Mucke::MediaPrivate::PlaybackRetry;
static void check(bool value, const char *why) { if (!value) { std::cerr << why << '\n'; std::exit(1); } }
int main() {
    PlaybackHealth health; health.begin(0);
    check(!health.tick(14999).stalled && health.tick(15000).stalled && !health.tick(16000).stalled, "Startup stall is reported once at15s");
    health.begin(20000); health.progress(21000);
    for (qint64 now = 22000; now < 81000; now += 1000) { health.progress(now); check(!health.tick(now).renewBudget, "Flapping/short playback cannot renew retry budget"); }
    health.progress(81000); check(health.tick(81000).renewBudget && !health.tick(82000).renewBudget, "Budget renews once after60s actual progress");
    health.cancel(); check(!health.tick(500000).stalled, "Paused/stopped output does not retry");
    health.begin(600000); health.progress(601000); health.tick(605000); health.progress(606000);
    for (qint64 now = 607000; now < 666000; now += 1000) { health.progress(now); check(!health.tick(now).renewBudget, "Progress interruption restarts stability interval"); }
    health.progress(666000); check(health.tick(666000).renewBudget, "Fresh uninterrupted60s restores budget");
    PlaybackRetry retry;
    check(PlaybackRetry::delayForAttempt(0) == 2000 && PlaybackRetry::delayForAttempt(1) == 5000
          && PlaybackRetry::delayForAttempt(2) == 15000 && PlaybackRetry::delayForAttempt(3) == 0,
          "Reader and playback share the bounded retry delays");
    check(retry.schedule() == 2000 && retry.pending(), "First retry starts with short delay");
    retry.cancel();
    check(!retry.begin() && !retry.pending(), "Switching back to Live cancels a pending retry");
    check(retry.schedule() == 2000 && retry.begin(), "A cancelled timer did not consume an attempt");
    check(retry.schedule() == 5000 && retry.begin(), "Second retry uses longer delay");
    check(retry.schedule() == 15000 && retry.begin(), "Third retry uses longest delay");
    check(retry.schedule() == 0 && !retry.pending(), "Only a started retry consumes the limit");
    retry.renewBudget();
    check(retry.schedule() == 2000, "Stable playback resets the retry delay");
    std::cout << "media health:15s stall,60s stable renewal, flap/pause/stop guards passed\n";
}
