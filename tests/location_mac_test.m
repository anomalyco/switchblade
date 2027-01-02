// Deterministic unit tests for libs/switchblade_host/mac/location_mac.m.
// Never instantiates a real CLLocationManager, never calls real requestLocation or permission
// prompts, and never performs network reverse geocoding.
// Run:
//   xcrun clang -std=c23 -fobjc-arc -O2 -Wall -Wextra -Werror \
//     -Ilibs/switchblade_host/mac -Ilibs/ui/mac \
//     -framework Cocoa -framework CoreLocation -framework MapKit \
//     tests/location_mac_test.m -o /tmp/location_mac_test && /tmp/location_mac_test
#define SB_LOCATION_MAC_TEST 1
#include "location_mac.m"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

@interface SBFakeLocationManager : NSObject
@property (nonatomic, assign) CLAuthorizationStatus authorizationStatus;
@property (nonatomic, assign) CLLocationAccuracy desiredAccuracy;
@property (nonatomic, weak) id<CLLocationManagerDelegate> delegate;
@property (nonatomic, assign) NSUInteger requestAuthCount;
@property (nonatomic, assign) NSUInteger requestLocationCount;
@property (nonatomic, assign) NSUInteger stopCount;
- (void)requestWhenInUseAuthorization;
- (void)requestLocation;
- (void)stopUpdatingLocation;
@end

@implementation SBFakeLocationManager
- (void)requestWhenInUseAuthorization { self.requestAuthCount++; }
- (void)requestLocation { self.requestLocationCount++; }
- (void)stopUpdatingLocation { self.stopCount++; }
@end

_Atomic(SwitchbladeDesktop *) g_desktop = NULL;

static CLAuthorizationStatus g_next_auth = kCLAuthorizationStatusAuthorizedAlways;
static NSMutableArray<SBFakeLocationManager *> *g_created_mgrs = nil;
static uint64_t g_post_count = 0;
static int64_t  g_last_post_a = 0;
static int64_t  g_last_post_b = 0;
static uint64_t g_reassert_count = 0;
static uint64_t g_geo_count = 0;
static uint64_t g_geo_last_seq = 0;
static double   g_geo_last_lat = 0.0;
static double   g_geo_last_lon = 0.0;

uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)host; (void)kind; (void)mods;
    g_post_count++;
    g_last_post_a = a;
    g_last_post_b = b;
    return 1;
}

void *blood_mac_nswindow(uint64_t host) {
    (void)host;
    return NULL;
}

void desktop_reassert_key(SwitchbladeDesktop *d, bool restore_status_level) {
    (void)d; (void)restore_status_level;
    g_reassert_count++;
}

static CLLocationManager *sb_loc_test_new_manager(void) {
    SBFakeLocationManager *fake = [[SBFakeLocationManager alloc] init];
    fake.authorizationStatus = g_next_auth;
    [g_created_mgrs addObject:fake];
    return (CLLocationManager *)fake;
}

static bool sb_loc_test_reverse_geocode(uint64_t seq, double rlat, double rlon) {
    g_geo_count++;
    g_geo_last_seq = seq;
    g_geo_last_lat = rlat;
    g_geo_last_lon = rlon;
    return true;
}

static void reset_test_state(SwitchbladeDesktop *d, uint64_t host, bool headless) {
    switchblade_location_shutdown();
    *d = (SwitchbladeDesktop){0};
    d->host = host;
    d->headless = headless;
    atomic_store(&d->visible, true);
    atomic_store(&g_desktop, d);
    atomic_store(&g_loc_last_auth, SWITCHBLADE_LOC_AUTH_UNAVAILABLE);
    g_created_mgrs = [NSMutableArray array];
    g_next_auth = kCLAuthorizationStatusAuthorizedAlways;
    g_post_count = 0;
    g_last_post_a = 0;
    g_last_post_b = 0;
    g_reassert_count = 0;
    g_geo_count = 0;
    g_geo_last_seq = 0;
    g_geo_last_lat = 0.0;
    g_geo_last_lon = 0.0;
}

static CLLocation *make_fix(double lat, double lon, double acc) {
    return [[CLLocation alloc]
        initWithCoordinate:CLLocationCoordinate2DMake(lat, lon)
        altitude:0.0
        horizontalAccuracy:acc
        verticalAccuracy:0.0
        timestamp:[NSDate dateWithTimeIntervalSince1970:1800000000]];
}

static void test_rounding_and_formatting(void) {
    double lat = 0.0, lon = 0.0;
    assert(sb_loc_round_coord(37.7749, -122.4194, &lat, &lon));
    assert(fabs(lat - 37.77) < 1e-9 && fabs(lon + 122.42) < 1e-9);

    assert(sb_loc_round_coord(51.505, -0.004, &lat, &lon));
    assert(fabs(lat - 51.51) < 1e-9 && lon == 0.0 && !signbit(lon));

    assert(sb_loc_round_coord(-0.004, 10.126, &lat, &lon));
    assert(lat == 0.0 && !signbit(lat) && fabs(lon - 10.13) < 1e-9);

    assert(sb_loc_round_coord(90.0, 180.0, &lat, &lon));
    assert(sb_loc_round_coord(-90.0, -180.0, &lat, &lon));

    assert(!sb_loc_round_coord(NAN, 10.0, &lat, &lon));
    assert(!sb_loc_round_coord(10.0, NAN, &lat, &lon));
    assert(!sb_loc_round_coord(INFINITY, 10.0, &lat, &lon));
    assert(!sb_loc_round_coord(10.0, -INFINITY, &lat, &lon));
    assert(!sb_loc_round_coord(90.01, 0.0, &lat, &lon));
    assert(!sb_loc_round_coord(-90.01, 0.0, &lat, &lon));
    assert(!sb_loc_round_coord(0.0, 180.01, &lat, &lon));
    assert(!sb_loc_round_coord(0.0, -180.01, &lat, &lon));
    assert(!sb_loc_round_coord(0.0, 0.0, &lat, &lon));
    assert(!sb_loc_round_coord(-0.0, 0.0, &lat, &lon));
    assert(!sb_loc_round_coord(0.001, -0.001, &lat, &lon));

    assert(sb_loc_map_auth(kCLAuthorizationStatusAuthorizedAlways) == SWITCHBLADE_LOC_AUTH_AUTHORIZED);
    assert(sb_loc_map_auth(kCLAuthorizationStatusNotDetermined) == SWITCHBLADE_LOC_AUTH_NOT_DETERMINED);
    assert(sb_loc_map_auth(kCLAuthorizationStatusDenied) == SWITCHBLADE_LOC_AUTH_DENIED);
    assert(sb_loc_map_auth(kCLAuthorizationStatusRestricted) == SWITCHBLADE_LOC_AUTH_DENIED);

    char out[SB_LOC_REPLY_CAP];
    size_t n = sb_loc_format_ok(42, 51.504, -0.004, "London\tUK\n", "Europe/London\r", out, sizeof(out));
    assert(n > 0);
    assert(strcmp(out, "LOC_V1\t42\tOK\t51.50\t0.00\tLondon UK \tEurope/London \n") == 0);

    n = sb_loc_format_ok(43, 37.77, -122.42, "", NULL, out, sizeof(out));
    assert(n > 0);
    assert(strcmp(out, "LOC_V1\t43\tOK\t37.77\t-122.42\tCurrent Location\t\n") == 0);

    // Truncating inside a 3-byte UTF-8 sequence (e.g. "ab" + U+2014 E2 80 94) drops the partial char.
    char small[5];
    size_t sn = sb_loc_sanitize_field("ab\xE2\x80\x94z", small, sizeof(small));
    assert(sn == 2 && strcmp(small, "ab") == 0);
}

static void test_headless_and_null_host_guards(void) {
    SwitchbladeDesktop d = {0};
    reset_test_state(&d, 10, true);
    uint8_t buf[64];

    assert(switchblade_mac_location_auth_status(0) == SWITCHBLADE_LOC_AUTH_UNAVAILABLE);
    assert(switchblade_mac_location_request(0, 1) == 0);
    assert(switchblade_mac_location_read(0, buf, sizeof(buf)) == 0);
    assert(switchblade_mac_location_cancel(0) == 0);

    assert(switchblade_mac_location_auth_status(10) == SWITCHBLADE_LOC_AUTH_UNAVAILABLE);
    assert(switchblade_mac_location_request(10, 1) == 0);
    assert(switchblade_mac_location_read(10, buf, sizeof(buf)) == 0);
    assert(switchblade_mac_location_cancel(10) == 0);
    assert(g_created_mgrs.count == 0);
}

static void test_cancel_a_request_b_late_success_ignored(void) {
    SwitchbladeDesktop d = {0};
    reset_test_state(&d, 11, false);

    uint64_t seq_a = switchblade_mac_location_request(11, 1);
    assert(seq_a > 0 && g_created_mgrs.count == 1);
    SBFakeLocationManager *mgr_a = g_created_mgrs[0];
    SBLocationDelegate *del_a = (SBLocationDelegate *)mgr_a.delegate;
    assert(del_a != nil && del_a.seq == seq_a);
    assert(mgr_a.desiredAccuracy == kCLLocationAccuracyKilometer);
    assert(mgr_a.requestLocationCount == 1);

    assert(switchblade_mac_location_cancel(11) == 1);
    assert(mgr_a.delegate == nil && mgr_a.stopCount == 1);
    assert(g_loc_mgr == nil && g_loc_delegate == nil);

    uint64_t seq_b = switchblade_mac_location_request(11, 1);
    assert(seq_b > seq_a && g_created_mgrs.count == 2);
    SBFakeLocationManager *mgr_b = g_created_mgrs[1];
    SBLocationDelegate *del_b = (SBLocationDelegate *)mgr_b.delegate;
    assert(mgr_b != mgr_a && del_b != del_a && del_b.seq == seq_b);
    assert(mgr_b.requestLocationCount == 1);

    // Late success from A (and mismatched manager/delegate pairs) must be ignored while B waits.
    NSArray<CLLocation *> *fix_a = @[make_fix(40.7128, -74.0060, 50.0)];
    [del_a locationManager:(CLLocationManager *)mgr_a didUpdateLocations:fix_a];
    [del_a locationManager:(CLLocationManager *)mgr_b didUpdateLocations:fix_a];
    [del_b locationManager:(CLLocationManager *)mgr_a didUpdateLocations:fix_a];
    // Late reverse-geocode completion from A is also ignored.
    sb_loc_finish_ok_main(seq_a, 40.71, -74.01, "New York, NY", "America/New_York");

    assert(g_geo_count == 0 && g_post_count == 0);
    assert(g_loc_awaiting_fix && sb_loc_current_seq() == seq_b);
    assert(g_loc_mgr == (CLLocationManager *)mgr_b && g_loc_delegate == del_b);

    // B's own fix completes cleanly with rounded coordinates and releases B's manager.
    NSArray<CLLocation *> *fix_b = @[make_fix(37.7749, -122.4194, 100.0)];
    [del_b locationManager:(CLLocationManager *)mgr_b didUpdateLocations:fix_b];
    assert(g_geo_count == 1 && g_geo_last_seq == seq_b);
    assert(fabs(g_geo_last_lat - 37.77) < 1e-9 && fabs(g_geo_last_lon + 122.42) < 1e-9);
    assert(mgr_b.delegate == nil && g_loc_mgr == nil && g_loc_delegate == nil);

    sb_loc_finish_ok_main(seq_b, g_geo_last_lat, g_geo_last_lon, "San Francisco, CA", "America/Los_Angeles");
    assert(g_post_count == 1 && g_last_post_a == SWITCHBLADE_MENU_LOCATION_READY);
    assert(g_last_post_b == (int64_t)(seq_b & 0x7fffffffu));

    uint8_t buf[SB_LOC_REPLY_CAP];
    uint64_t rn = switchblade_mac_location_read(11, buf, sizeof(buf) - 1);
    assert(rn > 0);
    buf[rn] = '\0';
    char expected[SB_LOC_REPLY_CAP];
    snprintf(expected, sizeof(expected), "LOC_V1\t%llu\tOK\t37.77\t-122.42\tSan Francisco, CA\tAmerica/Los_Angeles\n",
             (unsigned long long)seq_b);
    assert(strcmp((const char *)buf, expected) == 0);
}

static void test_cancel_a_request_b_late_failure_ignored(void) {
    SwitchbladeDesktop d = {0};
    reset_test_state(&d, 12, false);

    uint64_t seq_a = switchblade_mac_location_request(12, 1);
    SBFakeLocationManager *mgr_a = g_created_mgrs[0];
    SBLocationDelegate *del_a = (SBLocationDelegate *)mgr_a.delegate;
    assert(seq_a > 0 && del_a != nil);
    assert(switchblade_mac_location_cancel(12) == 1);

    uint64_t seq_b = switchblade_mac_location_request(12, 1);
    SBFakeLocationManager *mgr_b = g_created_mgrs[1];
    SBLocationDelegate *del_b = (SBLocationDelegate *)mgr_b.delegate;
    assert(seq_b > seq_a && del_b != nil);

    NSError *denied = [NSError errorWithDomain:kCLErrorDomain code:kCLErrorDenied userInfo:nil];
    NSError *unknown = [NSError errorWithDomain:kCLErrorDomain code:kCLErrorLocationUnknown userInfo:nil];
    [del_a locationManager:(CLLocationManager *)mgr_a didFailWithError:denied];
    [del_a locationManager:(CLLocationManager *)mgr_a didFailWithError:unknown];
    [del_b locationManager:(CLLocationManager *)mgr_a didFailWithError:denied];

    assert(g_post_count == 0 && g_loc_awaiting_fix && sb_loc_current_seq() == seq_b);
    assert(atomic_load(&g_loc_last_auth) == SWITCHBLADE_LOC_AUTH_AUTHORIZED);

    // B still completes cleanly.
    [del_b locationManager:(CLLocationManager *)mgr_b didUpdateLocations:@[make_fix(47.6062, -122.3321, 80.0)]];
    assert(g_geo_count == 1 && g_geo_last_seq == seq_b);
    sb_loc_finish_ok_main(seq_b, g_geo_last_lat, g_geo_last_lon, "Seattle, WA", "America/Los_Angeles");
    assert(g_post_count == 1 && g_last_post_b == (int64_t)(seq_b & 0x7fffffffu));
}

static void test_replace_a_late_auth_ignored_and_auth_status_isolated(void) {
    SwitchbladeDesktop d = {0};
    reset_test_state(&d, 13, false);
    g_next_auth = kCLAuthorizationStatusNotDetermined;

    uint64_t seq_a = switchblade_mac_location_request(13, 1);
    SBFakeLocationManager *mgr_a = g_created_mgrs[0];
    SBLocationDelegate *del_a = (SBLocationDelegate *)mgr_a.delegate;
    assert(seq_a > 0 && mgr_a.requestAuthCount == 1 && gui2_location_perm_prompt_active());

    // Direct replacement without an explicit cancel detaches and stops A.
    uint64_t seq_b = switchblade_mac_location_request(13, 1);
    SBFakeLocationManager *mgr_b = g_created_mgrs[1];
    SBLocationDelegate *del_b = (SBLocationDelegate *)mgr_b.delegate;
    assert(seq_b > seq_a && mgr_a.delegate == nil && mgr_a.stopCount == 1);
    assert(mgr_b != mgr_a && del_b != del_a && mgr_b.requestAuthCount == 1);

    // Late authorization callbacks from A (both Denied and Authorized) must be ignored.
    mgr_a.authorizationStatus = kCLAuthorizationStatusDenied;
    [del_a locationManagerDidChangeAuthorization:(CLLocationManager *)mgr_a];
    mgr_a.authorizationStatus = kCLAuthorizationStatusAuthorizedAlways;
    [del_a locationManagerDidChangeAuthorization:(CLLocationManager *)mgr_a];
    [del_b locationManagerDidChangeAuthorization:(CLLocationManager *)mgr_a];

    assert(g_post_count == 0 && g_reassert_count == 0);
    assert(mgr_a.requestLocationCount == 0 && mgr_b.requestLocationCount == 0);
    assert(g_loc_awaiting_auth && gui2_location_perm_prompt_active());
    assert(atomic_load(&g_loc_last_auth) == SWITCHBLADE_LOC_AUTH_NOT_DETERMINED);

    // Non-prompting auth_status uses a separate manager and never touches B.
    assert(switchblade_mac_location_auth_status(13) == SWITCHBLADE_LOC_AUTH_NOT_DETERMINED);
    assert(g_created_mgrs.count == 3);
    SBFakeLocationManager *auth_mgr = g_created_mgrs[2];
    assert(auth_mgr != mgr_b && auth_mgr.delegate == nil);
    assert(auth_mgr.requestAuthCount == 0 && auth_mgr.requestLocationCount == 0);
    assert(g_loc_mgr == (CLLocationManager *)mgr_b && g_loc_delegate == del_b);

    // B's own authorization grant clears prompt guard, reasserts focus, and requests a fix on B.
    mgr_b.authorizationStatus = kCLAuthorizationStatusAuthorizedAlways;
    [del_b locationManagerDidChangeAuthorization:(CLLocationManager *)mgr_b];
    assert(!gui2_location_perm_prompt_active() && g_reassert_count == 1);
    assert(!g_loc_awaiting_auth && g_loc_awaiting_fix && mgr_b.requestLocationCount == 1);

    // Shutdown detaches and releases both the active request manager and the auth-status manager.
    switchblade_location_shutdown();
    assert(mgr_b.delegate == nil && mgr_b.stopCount == 1);
    assert(g_loc_mgr == nil && g_loc_delegate == nil && g_loc_auth_mgr == nil);

    // allow_prompt == 0 on NotDetermined never prompts and releases its manager.
    g_next_auth = kCLAuthorizationStatusNotDetermined;
    uint64_t seq_c = switchblade_mac_location_request(13, 0);
    assert(seq_c > seq_b && g_created_mgrs.count == 4);
    SBFakeLocationManager *mgr_c = g_created_mgrs[3];
    assert(mgr_c.requestAuthCount == 0 && mgr_c.requestLocationCount == 0);
    assert(mgr_c.delegate == nil && g_loc_mgr == nil && g_post_count == 1);
}

int main(void) {
    @autoreleasepool {
        test_rounding_and_formatting();
        test_headless_and_null_host_guards();
        test_cancel_a_request_b_late_success_ignored();
        test_cancel_a_request_b_late_failure_ignored();
        test_replace_a_late_auth_ignored_and_auth_status_isolated();
        switchblade_location_shutdown();
        atomic_store(&g_desktop, NULL);
    }
    printf("location_mac_test: all checks passed\n");
    return 0;
}
