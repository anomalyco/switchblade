// One-shot Core Location bridge for macOS automatic Weather (libs/switchblade_host/mac/location_mac.m).
// Never runs in headless mode, never uses continuous startUpdatingLocation, and never prompts unless
// the caller explicitly passes allow_prompt != 0. Coordinates are validated and rounded to 2 decimal
// places (normalizing -0.0 to 0.0) before reverse geocoding, buffering, or returning to Blood.
#include "desktop_internal.h"
#import <CoreLocation/CoreLocation.h>
#import <MapKit/MapKit.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <xlocale.h>

#define SB_LOC_AUTH_TIMEOUT_NS   (60uLL * NSEC_PER_SEC)
#define SB_LOC_FIX_TIMEOUT_NS    (12uLL * NSEC_PER_SEC)
#define SB_LOC_GEO_TIMEOUT_NS    (2500uLL * NSEC_PER_MSEC)
#define SB_LOC_LABEL_CAP         128u
#define SB_LOC_TZ_CAP            65u
#define SB_LOC_REPLY_CAP         384u

static bool sb_loc_round_coord(double lat_in, double lon_in, double *lat_out, double *lon_out) {
    if (!isfinite(lat_in) || !isfinite(lon_in)) return false;
    if (lat_in < -90.0 || lat_in > 90.0 || lon_in < -180.0 || lon_in > 180.0) return false;
    double lat = round(lat_in * 100.0) / 100.0;
    double lon = round(lon_in * 100.0) / 100.0;
    if (lat == 0.0) lat = 0.0;
    if (lon == 0.0) lon = 0.0;
    if (lat == 0.0 && lon == 0.0) return false;
    *lat_out = lat;
    *lon_out = lon;
    return true;
}

static uint64_t sb_loc_map_auth(CLAuthorizationStatus status) {
    switch (status) {
        case kCLAuthorizationStatusAuthorizedAlways:
            return SWITCHBLADE_LOC_AUTH_AUTHORIZED;
        case kCLAuthorizationStatusNotDetermined:
            return SWITCHBLADE_LOC_AUTH_NOT_DETERMINED;
        case kCLAuthorizationStatusDenied:
        case kCLAuthorizationStatusRestricted:
            return SWITCHBLADE_LOC_AUTH_DENIED;
        default:
            return SWITCHBLADE_LOC_AUTH_UNAVAILABLE;
    }
}

// Copy UTF-8 `src` into `dst` (at most `cap - 1` bytes), replacing ASCII control bytes with spaces
// and dropping any truncated trailing multi-byte UTF-8 code point.
static size_t sb_loc_sanitize_field(const char *src, char *dst, size_t cap) {
    if (!dst || cap == 0) return 0;
    if (!src) { dst[0] = '\0'; return 0; }
    size_t n = 0;
    size_t max = cap - 1;
    while (src[n] != '\0' && n < max) {
        unsigned char c = (unsigned char)src[n];
        dst[n] = (c < 0x20u || c == 0x7fu) ? ' ' : (char)c;
        n++;
    }
    if (src[n] != '\0' && n > 0) {
        // Walk back if we cut inside a multi-byte UTF-8 sequence.
        size_t i = n;
        while (i > 0 && (((unsigned char)dst[i - 1]) & 0xc0u) == 0x80u) i--;
        if (i > 0) {
            unsigned char lead = (unsigned char)dst[i - 1];
            size_t need = 1;
            if ((lead & 0xe0u) == 0xc0u) need = 2;
            else if ((lead & 0xf0u) == 0xe0u) need = 3;
            else if ((lead & 0xf8u) == 0xf0u) need = 4;
            if (need > 1 && (n - (i - 1)) < need) n = i - 1;
        }
    }
    dst[n] = '\0';
    return n;
}

static size_t sb_loc_format_ok(
    uint64_t seq, double lat, double lon,
    const char *label, const char *tz,
    char *out, size_t cap
) {
    double rlat = 0.0;
    double rlon = 0.0;
    if (!sb_loc_round_coord(lat, lon, &rlat, &rlon)) return 0;
    char clean_label[SB_LOC_LABEL_CAP];
    char clean_tz[SB_LOC_TZ_CAP];
    sb_loc_sanitize_field((label && label[0]) ? label : "Current Location", clean_label, sizeof(clean_label));
    if (!clean_label[0]) {
        memcpy(clean_label, "Current Location", sizeof("Current Location"));
    }
    sb_loc_sanitize_field(tz ? tz : "", clean_tz, sizeof(clean_tz));
    // NULL locale_t selects the C locale so decimal points never follow a comma LC_NUMERIC.
    int wrote = snprintf_l(
        out, cap, NULL,
        "LOC_V1\t%llu\tOK\t%.2f\t%.2f\t%s\t%s\n",
        (unsigned long long)seq, rlat, rlon, clean_label, clean_tz
    );
    if (wrote <= 0 || (size_t)wrote >= cap) return 0;
    return (size_t)wrote;
}

static size_t sb_loc_format_status(uint64_t seq, const char *status, char *out, size_t cap) {
    int wrote = snprintf_l(
        out, cap, NULL,
        "LOC_V1\t%llu\t%s\n",
        (unsigned long long)seq, status
    );
    if (wrote <= 0 || (size_t)wrote >= cap) return 0;
    return (size_t)wrote;
}

@class SBLocationDelegate;

#ifdef SB_LOCATION_MAC_TEST
static CLLocationManager *sb_loc_test_new_manager(void);
static bool sb_loc_test_reverse_geocode(uint64_t seq, double rlat, double rlon);
#endif

static pthread_mutex_t    g_loc_mu = PTHREAD_MUTEX_INITIALIZER;
static uint64_t           g_loc_next_seq = 1;
static uint64_t           g_loc_active_seq = 0;
static uint64_t           g_loc_host = 0;
static char               g_loc_reply[SB_LOC_REPLY_CAP];
static size_t             g_loc_reply_len = 0;
static _Atomic uint64_t   g_loc_last_auth = SWITCHBLADE_LOC_AUTH_UNAVAILABLE;
static _Atomic bool       g_loc_perm_prompt_active = false;

// Main-thread-only Core Location and reverse-geocoding state.
// Each active request owns a fresh `g_loc_mgr` + `g_loc_delegate` bound to its immutable `seq` so a
// late callback from a cancelled or replaced request can never be tagged as a newer request.
// `g_loc_auth_mgr` is kept strictly separate (no delegate, never prompts) for `auth_status`.
static CLLocationManager  *g_loc_auth_mgr = nil;
static CLLocationManager  *g_loc_mgr = nil;
static SBLocationDelegate *g_loc_delegate = nil;
static dispatch_source_t   g_loc_timer = nil;
static bool                g_loc_awaiting_auth = false;
static bool                g_loc_awaiting_fix = false;
static id                  g_loc_mk_req = nil;
#if !defined(__MAC_OS_X_VERSION_MIN_REQUIRED) || __MAC_OS_X_VERSION_MIN_REQUIRED < 260000
static CLGeocoder         *g_loc_cl_geo = nil;
#endif

bool gui2_location_perm_prompt_active(void) {
    return atomic_load(&g_loc_perm_prompt_active);
}

static CLLocationManager *sb_loc_new_manager_main(void) {
#ifdef SB_LOCATION_MAC_TEST
    return sb_loc_test_new_manager();
#else
    return [[CLLocationManager alloc] init];
#endif
}

static void sb_loc_release_request_manager_main(bool stop_updates) {
    CLLocationManager *old_mgr = g_loc_mgr;
    g_loc_mgr = nil;
    g_loc_delegate = nil;
    if (old_mgr) {
        old_mgr.delegate = nil;
        if (stop_updates) [old_mgr stopUpdatingLocation];
    }
}

static void sb_loc_cancel_timer_main(void) {
    if (g_loc_timer) {
        dispatch_source_cancel(g_loc_timer);
        g_loc_timer = nil;
    }
}

static void sb_loc_cancel_geocode_main(void) {
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    if (g_loc_mk_req) {
        if (@available(macOS 26.0, *)) {
            [(MKReverseGeocodingRequest *)g_loc_mk_req cancel];
        }
        g_loc_mk_req = nil;
    }
#endif
#if !defined(__MAC_OS_X_VERSION_MIN_REQUIRED) || __MAC_OS_X_VERSION_MIN_REQUIRED < 260000
    if (g_loc_cl_geo) {
        [g_loc_cl_geo cancelGeocode];
        g_loc_cl_geo = nil;
    }
#endif
}

static void sb_loc_arm_timer_main(uint64_t delay_ns, dispatch_block_t handler) {
    sb_loc_cancel_timer_main();
    dispatch_source_t src = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
    if (!src) return;
    dispatch_source_set_timer(src, dispatch_time(DISPATCH_TIME_NOW, (int64_t)delay_ns), DISPATCH_TIME_FOREVER, 50uLL * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(src, handler);
    g_loc_timer = src;
    dispatch_resume(src);
}

static uint64_t sb_loc_current_seq(void) {
    pthread_mutex_lock(&g_loc_mu);
    uint64_t seq = g_loc_active_seq;
    pthread_mutex_unlock(&g_loc_mu);
    return seq;
}

static void sb_loc_publish_main(uint64_t seq, const char *rec, size_t len) {
    uint64_t host = 0;
    pthread_mutex_lock(&g_loc_mu);
    if (seq == 0 || g_loc_active_seq != seq) {
        pthread_mutex_unlock(&g_loc_mu);
        return;
    }
    g_loc_active_seq = 0;
    host = g_loc_host;
    if (rec && len > 0 && len <= sizeof(g_loc_reply)) {
        memcpy(g_loc_reply, rec, len);
        g_loc_reply_len = len;
    } else {
        g_loc_reply_len = 0;
    }
    pthread_mutex_unlock(&g_loc_mu);

    g_loc_awaiting_auth = false;
    g_loc_awaiting_fix = false;
    atomic_store(&g_loc_perm_prompt_active, false);
    sb_loc_cancel_timer_main();
    sb_loc_cancel_geocode_main();
    sb_loc_release_request_manager_main(false);

    SwitchbladeDesktop *d = desktop_for(host);
    if (d && d == desktop_current() && !d->headless) {
        desktop_post_menu(d, SWITCHBLADE_MENU_LOCATION_READY, (int32_t)(seq & 0x7fffffffu));
    }
}

static void sb_loc_finish_status_main(uint64_t seq, const char *status) {
    char buf[SB_LOC_REPLY_CAP];
    size_t len = sb_loc_format_status(seq, status, buf, sizeof(buf));
    sb_loc_publish_main(seq, buf, len);
}

static void sb_loc_finish_ok_main(uint64_t seq, double rlat, double rlon, const char *label, const char *tz) {
    char buf[SB_LOC_REPLY_CAP];
    size_t len = sb_loc_format_ok(seq, rlat, rlon, label, tz, buf, sizeof(buf));
    if (len == 0) {
        sb_loc_finish_status_main(seq, "UNAVAILABLE");
        return;
    }
    sb_loc_publish_main(seq, buf, len);
}

static void sb_loc_reassert_after_prompt_main(void) {
    pthread_mutex_lock(&g_loc_mu);
    uint64_t host = g_loc_host;
    pthread_mutex_unlock(&g_loc_mu);
    SwitchbladeDesktop *d = desktop_for(host);
    if (d && d == desktop_current() && !d->headless && atomic_load(&d->visible)) {
        desktop_reassert_key(d, false);
    }
}

static void sb_loc_reverse_geocode_main(uint64_t seq, double rlat, double rlon) {
    sb_loc_cancel_geocode_main();
#ifdef SB_LOCATION_MAC_TEST
    if (sb_loc_test_reverse_geocode(seq, rlat, rlon)) return;
#endif
    NSString *fallback_tz = NSTimeZone.localTimeZone.name ?: @"";
    // Fall back to "Current Location" with the rounded fix if reverse geocoding is slow.
    sb_loc_arm_timer_main(SB_LOC_GEO_TIMEOUT_NS, ^{
        if (sb_loc_current_seq() != seq) return;
        sb_loc_finish_ok_main(seq, rlat, rlon, "Current Location", fallback_tz.UTF8String);
    });

    CLLocation *rounded = [[CLLocation alloc] initWithLatitude:rlat longitude:rlon];

#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    if (@available(macOS 26.0, *)) {
        MKReverseGeocodingRequest *req = [[MKReverseGeocodingRequest alloc] initWithLocation:rounded];
        if (!req) {
            sb_loc_finish_ok_main(seq, rlat, rlon, "Current Location", fallback_tz.UTF8String);
            return;
        }
        g_loc_mk_req = req;
        [req getMapItemsWithCompletionHandler:^(NSArray<MKMapItem *> * _Nullable items, NSError * _Nullable error) {
            dispatch_async(dispatch_get_main_queue(), ^{
                if (sb_loc_current_seq() != seq || g_loc_mk_req != req) return;
                NSString *label = @"Current Location";
                NSString *tz = fallback_tz;
                MKMapItem *item = (!error && items.count > 0) ? items.firstObject : nil;
                if (item) {
                    MKAddressRepresentations *rep = item.addressRepresentations;
                    if (rep.cityWithContext.length > 0) label = rep.cityWithContext;
                    else if (rep.cityName.length > 0) label = rep.cityName;
                    else if (rep.regionName.length > 0) label = rep.regionName;
                    if (item.timeZone.name.length > 0) tz = item.timeZone.name;
                }
                sb_loc_finish_ok_main(seq, rlat, rlon, label.UTF8String, tz.UTF8String);
            });
        }];
        return;
    }
#endif

#if !defined(__MAC_OS_X_VERSION_MIN_REQUIRED) || __MAC_OS_X_VERSION_MIN_REQUIRED < 260000
    CLGeocoder *geo = [[CLGeocoder alloc] init];
    g_loc_cl_geo = geo;
    [geo reverseGeocodeLocation:rounded completionHandler:^(NSArray<CLPlacemark *> * _Nullable placemarks, NSError * _Nullable error) {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (sb_loc_current_seq() != seq || g_loc_cl_geo != geo) return;
            NSString *label = @"Current Location";
            NSString *tz = fallback_tz;
            CLPlacemark *pm = (!error && placemarks.count > 0) ? placemarks.firstObject : nil;
            if (pm) {
                NSString *city = pm.locality.length > 0 ? pm.locality : pm.subAdministrativeArea;
                NSString *region = pm.administrativeArea;
                NSString *country = pm.country;
                if (city.length > 0 && region.length > 0 && ![region isEqualToString:city]) {
                    label = [NSString stringWithFormat:@"%@, %@", city, region];
                } else if (city.length > 0 && country.length > 0 && ![country isEqualToString:city]) {
                    label = [NSString stringWithFormat:@"%@, %@", city, country];
                } else if (city.length > 0) {
                    label = city;
                } else if (region.length > 0) {
                    label = region;
                }
                if (pm.timeZone.name.length > 0) tz = pm.timeZone.name;
            }
            sb_loc_finish_ok_main(seq, rlat, rlon, label.UTF8String, tz.UTF8String);
        });
    }];
    return;
#endif

    sb_loc_finish_ok_main(seq, rlat, rlon, "Current Location", fallback_tz.UTF8String);
}

static void sb_loc_begin_fix_main(uint64_t seq, CLLocationManager *mgr) {
    g_loc_awaiting_auth = false;
    g_loc_awaiting_fix = true;
    atomic_store(&g_loc_perm_prompt_active, false);
    sb_loc_arm_timer_main(SB_LOC_FIX_TIMEOUT_NS, ^{
        if (sb_loc_current_seq() != seq || g_loc_mgr != mgr) return;
        sb_loc_release_request_manager_main(true);
        sb_loc_finish_status_main(seq, "TIMEOUT");
    });
    [mgr requestLocation];
}

@interface SBLocationDelegate : NSObject <CLLocationManagerDelegate>
@property (nonatomic, readonly) uint64_t seq;
- (instancetype)initWithSeq:(uint64_t)seq NS_DESIGNATED_INITIALIZER;
- (instancetype)init NS_UNAVAILABLE;
@end

static bool sb_loc_is_active_callback_main(SBLocationDelegate *delegate, CLLocationManager *manager) {
    if (!delegate || !manager || delegate.seq == 0) return false;
    if (delegate != g_loc_delegate || manager != g_loc_mgr) return false;
    return sb_loc_current_seq() == delegate.seq;
}

@implementation SBLocationDelegate

- (instancetype)initWithSeq:(uint64_t)seq {
    self = [super init];
    if (self) _seq = seq;
    return self;
}

- (void)locationManagerDidChangeAuthorization:(CLLocationManager *)manager {
    if (!sb_loc_is_active_callback_main(self, manager)) return;
    uint64_t seq = self.seq;
    uint64_t mapped = sb_loc_map_auth(manager.authorizationStatus);
    atomic_store(&g_loc_last_auth, mapped);
    if (!g_loc_awaiting_auth) return;
    if (mapped == SWITCHBLADE_LOC_AUTH_NOT_DETERMINED) return;
    bool was_prompting = atomic_exchange(&g_loc_perm_prompt_active, false);
    if (was_prompting) sb_loc_reassert_after_prompt_main();
    if (mapped == SWITCHBLADE_LOC_AUTH_AUTHORIZED) {
        sb_loc_begin_fix_main(seq, manager);
    } else if (mapped == SWITCHBLADE_LOC_AUTH_DENIED) {
        sb_loc_finish_status_main(seq, "DENIED");
    } else {
        sb_loc_finish_status_main(seq, "UNAVAILABLE");
    }
}

- (void)locationManager:(CLLocationManager *)manager didUpdateLocations:(NSArray<CLLocation *> *)locations {
    if (!sb_loc_is_active_callback_main(self, manager) || !g_loc_awaiting_fix) return;
    uint64_t seq = self.seq;
    double rlat = 0.0;
    double rlon = 0.0;
    bool found = false;
    for (NSUInteger i = locations.count; i > 0; i--) {
        CLLocation *loc = locations[i - 1];
        if (loc.horizontalAccuracy < 0.0) continue;
        if (sb_loc_round_coord(loc.coordinate.latitude, loc.coordinate.longitude, &rlat, &rlon)) {
            found = true;
            break;
        }
    }
    if (!found) {
        sb_loc_finish_status_main(seq, "UNAVAILABLE");
        return;
    }
    g_loc_awaiting_fix = false;
    sb_loc_release_request_manager_main(false);
    sb_loc_reverse_geocode_main(seq, rlat, rlon);
}

- (void)locationManager:(CLLocationManager *)manager didFailWithError:(NSError *)error {
    if (!sb_loc_is_active_callback_main(self, manager) || !g_loc_awaiting_fix) return;
    uint64_t seq = self.seq;
    if ([error.domain isEqualToString:kCLErrorDomain] && error.code == kCLErrorDenied) {
        atomic_store(&g_loc_last_auth, SWITCHBLADE_LOC_AUTH_DENIED);
        sb_loc_finish_status_main(seq, "DENIED");
        return;
    }
    sb_loc_finish_status_main(seq, "UNAVAILABLE");
}

@end

static void sb_loc_cancel_main(void) {
    g_loc_awaiting_auth = false;
    g_loc_awaiting_fix = false;
    atomic_store(&g_loc_perm_prompt_active, false);
    sb_loc_cancel_timer_main();
    sb_loc_cancel_geocode_main();
    sb_loc_release_request_manager_main(true);
}

static void sb_loc_start_main(uint64_t host, uint64_t seq, bool allow_prompt) {
    if (sb_loc_current_seq() != seq) return;
    SwitchbladeDesktop *d = desktop_for(host);
    if (!d || d != desktop_current() || d->headless) {
        sb_loc_finish_status_main(seq, "UNAVAILABLE");
        return;
    }
    sb_loc_cancel_main();

    SBLocationDelegate *delegate = [[SBLocationDelegate alloc] initWithSeq:seq];
    CLLocationManager *mgr = sb_loc_new_manager_main();
    if (!mgr) {
        sb_loc_finish_status_main(seq, "UNAVAILABLE");
        return;
    }
    mgr.desiredAccuracy = kCLLocationAccuracyKilometer;
    g_loc_delegate = delegate;
    g_loc_mgr = mgr;
    mgr.delegate = delegate;

    uint64_t auth = sb_loc_map_auth(mgr.authorizationStatus);
    atomic_store(&g_loc_last_auth, auth);
    if (auth == SWITCHBLADE_LOC_AUTH_AUTHORIZED) {
        sb_loc_begin_fix_main(seq, mgr);
    } else if (auth == SWITCHBLADE_LOC_AUTH_NOT_DETERMINED) {
        if (!allow_prompt) {
            sb_loc_finish_status_main(seq, "UNAVAILABLE");
            return;
        }
        g_loc_awaiting_auth = true;
        atomic_store(&g_loc_perm_prompt_active, true);
        sb_loc_arm_timer_main(SB_LOC_AUTH_TIMEOUT_NS, ^{
            if (sb_loc_current_seq() != seq || g_loc_mgr != mgr) return;
            sb_loc_finish_status_main(seq, "TIMEOUT");
        });
        [mgr requestWhenInUseAuthorization];
    } else if (auth == SWITCHBLADE_LOC_AUTH_DENIED) {
        sb_loc_finish_status_main(seq, "DENIED");
    } else {
        sb_loc_finish_status_main(seq, "UNAVAILABLE");
    }
}

void switchblade_location_shutdown(void) {
    pthread_mutex_lock(&g_loc_mu);
    g_loc_active_seq = 0;
    g_loc_host = 0;
    g_loc_reply_len = 0;
    pthread_mutex_unlock(&g_loc_mu);
    atomic_store(&g_loc_perm_prompt_active, false);
    if ([NSThread isMainThread]) {
        sb_loc_cancel_main();
        g_loc_auth_mgr = nil;
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (sb_loc_current_seq() != 0) return;
            sb_loc_cancel_main();
            g_loc_auth_mgr = nil;
        });
    }
}

uint64_t switchblade_mac_location_auth_status(uint64_t host) {
    if (host == 0) return SWITCHBLADE_LOC_AUTH_UNAVAILABLE;
    SwitchbladeDesktop *d = desktop_for(host);
    if (!d || d->headless) return SWITCHBLADE_LOC_AUTH_UNAVAILABLE;
    if (![NSThread isMainThread]) return atomic_load(&g_loc_last_auth);
    @autoreleasepool {
        if (!g_loc_auth_mgr) g_loc_auth_mgr = sb_loc_new_manager_main();
        if (!g_loc_auth_mgr) return SWITCHBLADE_LOC_AUTH_UNAVAILABLE;
        uint64_t auth = sb_loc_map_auth(g_loc_auth_mgr.authorizationStatus);
        atomic_store(&g_loc_last_auth, auth);
        return auth;
    }
}

uint64_t switchblade_mac_location_request(uint64_t host, uint64_t allow_prompt) {
    if (host == 0) return 0;
    SwitchbladeDesktop *d = desktop_for(host);
    if (!d || d->headless) return 0;
    pthread_mutex_lock(&g_loc_mu);
    uint64_t seq = g_loc_next_seq++;
    if (seq == 0) seq = g_loc_next_seq++;
    g_loc_active_seq = seq;
    g_loc_host = host;
    g_loc_reply_len = 0;
    pthread_mutex_unlock(&g_loc_mu);

    bool prompt = allow_prompt != 0;
    if ([NSThread isMainThread]) {
        @autoreleasepool { sb_loc_start_main(host, seq, prompt); }
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
            @autoreleasepool { sb_loc_start_main(host, seq, prompt); }
        });
    }
    return seq;
}

uint64_t switchblade_mac_location_read(uint64_t host, uint8_t *buf, uint64_t cap) {
    if (host == 0 || !buf || cap == 0) return 0;
    SwitchbladeDesktop *d = desktop_for(host);
    if (!d || d->headless) return 0;
    pthread_mutex_lock(&g_loc_mu);
    if (g_loc_host != host || g_loc_reply_len == 0) {
        pthread_mutex_unlock(&g_loc_mu);
        return 0;
    }
    size_t n = g_loc_reply_len;
    g_loc_reply_len = 0;
    if (n > (size_t)cap) {
        pthread_mutex_unlock(&g_loc_mu);
        return 0;
    }
    memcpy(buf, g_loc_reply, n);
    pthread_mutex_unlock(&g_loc_mu);
    return (uint64_t)n;
}

uint64_t switchblade_mac_location_cancel(uint64_t host) {
    if (host == 0) return 0;
    SwitchbladeDesktop *d = desktop_for(host);
    if (!d || d->headless) return 0;
    pthread_mutex_lock(&g_loc_mu);
    g_loc_active_seq = 0;
    g_loc_reply_len = 0;
    pthread_mutex_unlock(&g_loc_mu);
    if ([NSThread isMainThread]) {
        @autoreleasepool { sb_loc_cancel_main(); }
    } else {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (sb_loc_current_seq() == 0) sb_loc_cancel_main();
        });
    }
    return 1;
}
