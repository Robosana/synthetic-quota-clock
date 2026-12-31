#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "backoff.h"
#include "quota_parse.h"

static quota_snapshot_t parse_ok(const char *json)
{
    quota_snapshot_t s;
    assert(quota_parse_json(json, strlen(json), &s));
    return s;
}

static void test_current_plan_and_search(void)
{
    quota_snapshot_t s = parse_ok(
        "{\"subscription\":{\"limit\":500,\"requests\":0},"
        "\"search\":{\"hourly\":{\"limit\":250,\"requests\":10,"
        "\"renewsAt\":\"2026-12-22T12:00:00Z\"}},"
        "\"planWeeklyLimit\":{\"percentRemaining\":99.47981765714286,"
        "\"nextRegenAt\":\"2026-12-22T13:00:00Z\",\"nextRegenPercent\":2}}");
    assert(s.general_available);
    assert(s.general_remaining == 99);
    assert(fabs(s.general_percent - 99.47981765714286) < 1e-9);
    assert(s.search_available);
    assert(s.search_remaining == 96);
}

static void test_data_wrapper(void)
{
    quota_snapshot_t s = parse_ok(
        "{\"data\":{\"planWeeklyLimit\":{\"percentRemaining\":38.4},"
        "\"search\":{\"hourly\":{\"limit\":250,\"requests\":1}}}}");
    assert(s.general_remaining == 38);
    assert(s.search_remaining == 100);
}

static void test_legacy_weekly(void)
{
    quota_snapshot_t s = parse_ok(
        "{\"weeklyTokenLimit\":{\"percentRemaining\":82.5},"
        "\"search\":{\"hourly\":{\"limit\":250,\"requests\":32}}}");
    assert(s.general_remaining == 83);
    assert(s.search_remaining == 87);
}

static void test_legacy_rolling(void)
{
    quota_snapshot_t s = parse_ok(
        "{\"rollingFiveHourLimit\":{\"remaining\":120,\"max\":135,\"limited\":false}}");
    assert(s.general_remaining == 89);

    s = parse_ok(
        "{\"rollingFiveHourLimit\":{\"remaining\":0,\"max\":135,\"limited\":true}}");
    assert(s.general_remaining == 0);
}

static void test_subscription_fallback(void)
{
    quota_snapshot_t s = parse_ok("{\"subscription\":{\"limit\":135,\"requests\":27}}");
    assert(s.general_remaining == 80);
    assert(!s.search_available);
}

static void test_missing_and_invalid_values(void)
{
    quota_snapshot_t s = parse_ok("{}");
    assert(!s.search_available);
    assert(!s.general_available);

    s = parse_ok(
        "{\"planWeeklyLimit\":{\"percentRemaining\":-10},"
        "\"search\":{\"hourly\":{\"limit\":0,\"requests\":5}}}");
    assert(s.general_available && s.general_remaining == 0);
    assert(!s.search_available);

    s = parse_ok(
        "{\"planWeeklyLimit\":{\"percentRemaining\":150},"
        "\"search\":{\"hourly\":{\"limit\":10,\"requests\":50}}}");
    assert(s.general_remaining == 100);
    assert(s.search_available && s.search_remaining == 0);

    quota_snapshot_t invalid;
    assert(!quota_parse_json("not json", 8, &invalid));
    assert(!quota_parse_json("[]", 2, &invalid));
}

static void test_rounding(void)
{
    assert(quota_round_remaining(-1) == 0);
    assert(quota_round_remaining(0) == 0);
    assert(quota_round_remaining(0.49) == 0);
    assert(quota_round_remaining(0.5) == 1);
    assert(quota_round_remaining(99.49) == 99);
    assert(quota_round_remaining(99.5) == 100);
    assert(quota_round_remaining(101) == 100);
}

static void test_jitter(void)
{
    assert(schedule_apply_jitter(300000, 0) == 300000);
    assert(schedule_apply_jitter(300000, 100) == 330000);
    assert(schedule_apply_jitter(300000, -100) == 270000);
    assert(schedule_apply_jitter(300000, 500) == 330000);
    assert(schedule_apply_jitter(300000, -500) == 270000);
    assert(schedule_apply_jitter(1000, -100) == 1000);
}

static void test_backoff(void)
{
    assert(schedule_error_base_ms(300000, 0) == 60000);
    assert(schedule_error_base_ms(300000, 1) == 60000);
    assert(schedule_error_base_ms(300000, 2) == 120000);
    assert(schedule_error_base_ms(300000, 3) == 240000);
    assert(schedule_error_base_ms(300000, 4) == 480000);
    assert(schedule_error_base_ms(300000, 5) == 960000);
    assert(schedule_error_base_ms(300000, 6) == 1800000);
    assert(schedule_error_base_ms(300000, 50) == 1800000);
    assert(schedule_error_base_ms(3600000, 2) == 120000);
    assert(schedule_error_base_ms(3600000, 50) == 3600000);
    assert(schedule_error_base_ms(60000, 50) == 1800000);

    assert(schedule_auth_base_ms(300000) == 1800000);
    assert(schedule_auth_base_ms(3600000) == 3600000);

    assert(schedule_retry_after_ms(300000, 0) == 1000);
    assert(schedule_retry_after_ms(300000, 5) == 5000);
    assert(schedule_retry_after_ms(300000, 3600) == 1800000);
    assert(schedule_retry_after_ms(3600000, 4000) == 3600000);
}

int main(void)
{
    test_current_plan_and_search();
    test_data_wrapper();
    test_legacy_weekly();
    test_legacy_rolling();
    test_subscription_fallback();
    test_missing_and_invalid_values();
    test_rounding();
    test_jitter();
    test_backoff();
    puts("quota_core host tests passed");
    return 0;
}
