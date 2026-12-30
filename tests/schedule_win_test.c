// clang -std=c23 -Wall -Wextra -Werror tests/schedule_win_test.c -lole32 -loleaut32 -luuid -lshell32 -o .build/schedule_win_test.exe
// Exercise the COM activation and Create Event recurrence boundaries without opening Outlook.
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <assert.h>

static int lookups;
static int launches;
static IDispatch *mock_app_ptr;

static HRESULT mock_create_instance(REFCLSID id, LPUNKNOWN outer, DWORD context, REFIID iid,
                                    LPVOID *out) {
    (void)id; (void)outer; (void)context; (void)iid;
    ++launches;
    if (!mock_app_ptr) return REGDB_E_CLASSNOTREG;
    (void)mock_app_ptr->lpVtbl->AddRef(mock_app_ptr);
    *out = mock_app_ptr;
    return S_OK;
}

#define CLSIDFromProgID(name, out) (*(out) = CLSID_NULL, S_OK)
#define GetActiveObject(id, reserved, out) (++lookups, MK_E_UNAVAILABLE)
#define CoCreateInstance(id, outer, context, iid, out) \
    mock_create_instance((id), (outer), (context), (iid), (out))
#include "../libs/switchblade_host/win/schedule_win.c"

static_assert(OL_RECUR_DAILY == 0, "olRecursDaily");
static_assert(OL_RECUR_WEEKLY == 1, "olRecursWeekly");
static_assert(OL_RECUR_MONTHLY == 2, "olRecursMonthly");
static_assert(OL_RECUR_YEARLY == 5, "olRecursYearly (3 is olRecursMonthNth)");

uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)host; (void)kind; (void)mods; (void)a; (void)b;
    assert(0);
    return 0;
}

enum {
    MOCK_APP = 1,
    MOCK_SESSION,
    MOCK_FOLDER,
    MOCK_ITEM,
    MOCK_RECUR,
};

enum {
    DID_SESSION = 100,
    DID_GET_DEFAULT_FOLDER,
    DID_CREATE_ITEM,
    DID_SUBJECT,
    DID_START,
    DID_END,
    DID_ALL_DAY,
    DID_GET_RECUR,
    DID_SAVE,
    DID_RECUR_TYPE,
    DID_PATTERN_START,
    DID_INTERVAL,
    DID_NO_END,
    DID_DOW_MASK,
    DID_MONTH_OF_YEAR,
    DID_DAY_OF_MONTH,
};

typedef struct {
    IDispatch disp;
    int kind;
    ULONG refs;
} MockDisp;

typedef struct {
    bool got_recur;
    int recur_puts;
    bool has_type;
    long recur_type;
    bool has_start;
    bool has_interval;
    long interval;
    bool has_no_end;
    bool no_end;
    bool has_dow;
    long dow;
    bool has_month;
    long month;
    bool has_day;
    long day;
    int saves;
} MockRec;

static MockDisp g_app, g_session, g_folder, g_item, g_recur;
static MockRec g_rec;

static HRESULT STDMETHODCALLTYPE mock_qi(IDispatch *self, REFIID riid, void **out) {
    (void)self; (void)riid;
    if (out) *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE mock_addref(IDispatch *self) {
    MockDisp *m = (MockDisp *)self;
    return ++m->refs;
}

static ULONG STDMETHODCALLTYPE mock_release(IDispatch *self) {
    MockDisp *m = (MockDisp *)self;
    assert(m->refs > 0u);
    return --m->refs;
}

static HRESULT STDMETHODCALLTYPE mock_type_count(IDispatch *self, UINT *count) {
    (void)self;
    if (count) *count = 0u;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE mock_type_info(IDispatch *self, UINT idx, LCID lcid,
                                                ITypeInfo **info) {
    (void)self; (void)idx; (void)lcid;
    if (info) *info = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE mock_get_ids(IDispatch *self, REFIID riid, LPOLESTR *names,
                                              UINT count, LCID lcid, DISPID *ids) {
    (void)self; (void)riid; (void)lcid;
    if (count != 1u || !names || !names[0] || !ids) return E_INVALIDARG;
    static const struct {
        const wchar_t *name;
        DISPID id;
    } table[] = {
        { L"Session", DID_SESSION },
        { L"GetDefaultFolder", DID_GET_DEFAULT_FOLDER },
        { L"CreateItem", DID_CREATE_ITEM },
        { L"Subject", DID_SUBJECT },
        { L"Start", DID_START },
        { L"End", DID_END },
        { L"AllDayEvent", DID_ALL_DAY },
        { L"GetRecurrencePattern", DID_GET_RECUR },
        { L"Save", DID_SAVE },
        { L"RecurrenceType", DID_RECUR_TYPE },
        { L"PatternStartDate", DID_PATTERN_START },
        { L"Interval", DID_INTERVAL },
        { L"NoEndDate", DID_NO_END },
        { L"DayOfWeekMask", DID_DOW_MASK },
        { L"MonthOfYear", DID_MONTH_OF_YEAR },
        { L"DayOfMonth", DID_DAY_OF_MONTH },
    };
    for (size_t i = 0u; i < sizeof(table) / sizeof(table[0]); i++) {
        if (wcscmp(names[0], table[i].name) == 0) {
            ids[0] = table[i].id;
            return S_OK;
        }
    }
    return DISP_E_UNKNOWNNAME;
}

static void mock_ret_disp(VARIANT *out, MockDisp *target) {
    assert(out != NULL);
    V_VT(out) = VT_DISPATCH;
    V_DISPATCH(out) = &target->disp;
    (void)target->disp.lpVtbl->AddRef(&target->disp);
}

static HRESULT STDMETHODCALLTYPE mock_invoke(IDispatch *self, DISPID id, REFIID riid, LCID lcid,
                                             WORD flags, DISPPARAMS *dp, VARIANT *out,
                                             EXCEPINFO *excep, UINT *arg_err) {
    (void)riid; (void)lcid; (void)excep; (void)arg_err;
    MockDisp *m = (MockDisp *)self;
    if (m->kind == MOCK_APP && id == DID_SESSION && (flags & DISPATCH_PROPERTYGET)) {
        mock_ret_disp(out, &g_session);
        return S_OK;
    }
    if (m->kind == MOCK_SESSION && id == DID_GET_DEFAULT_FOLDER && (flags & DISPATCH_METHOD)) {
        assert(dp && dp->cArgs == 1u && dp->rgvarg[0].vt == VT_I4);
        assert(dp->rgvarg[0].lVal == OL_FOLDER_CALENDAR);
        mock_ret_disp(out, &g_folder);
        return S_OK;
    }
    if (m->kind == MOCK_APP && id == DID_CREATE_ITEM && (flags & DISPATCH_METHOD)) {
        assert(dp && dp->cArgs == 1u && dp->rgvarg[0].vt == VT_I4);
        assert(dp->rgvarg[0].lVal == OL_APPOINTMENT_ITEM);
        mock_ret_disp(out, &g_item);
        return S_OK;
    }
    if (m->kind == MOCK_ITEM) {
        if ((flags & DISPATCH_PROPERTYPUT) &&
            (id == DID_SUBJECT || id == DID_START || id == DID_END || id == DID_ALL_DAY)) {
            return S_OK;
        }
        if (id == DID_GET_RECUR && (flags & DISPATCH_METHOD)) {
            g_rec.got_recur = true;
            mock_ret_disp(out, &g_recur);
            return S_OK;
        }
        if (id == DID_SAVE && (flags & DISPATCH_METHOD)) {
            g_rec.saves++;
            return S_OK;
        }
    }
    if (m->kind == MOCK_RECUR && (flags & DISPATCH_PROPERTYPUT)) {
        assert(dp && dp->cArgs == 1u);
        const VARIANT *v = &dp->rgvarg[0];
        // Outlook requires RecurrenceType to be written before any other pattern property.
        if (g_rec.recur_puts == 0) assert(id == DID_RECUR_TYPE);
        g_rec.recur_puts++;
        switch (id) {
        case DID_RECUR_TYPE:
            assert(v->vt == VT_I4);
            g_rec.has_type = true;
            g_rec.recur_type = v->lVal;
            return S_OK;
        case DID_PATTERN_START:
            assert(v->vt == VT_DATE);
            g_rec.has_start = true;
            return S_OK;
        case DID_INTERVAL:
            assert(v->vt == VT_I4);
            g_rec.has_interval = true;
            g_rec.interval = v->lVal;
            return S_OK;
        case DID_NO_END:
            assert(v->vt == VT_BOOL);
            g_rec.has_no_end = true;
            g_rec.no_end = v->boolVal != VARIANT_FALSE;
            return S_OK;
        case DID_DOW_MASK:
            assert(v->vt == VT_I4);
            g_rec.has_dow = true;
            g_rec.dow = v->lVal;
            return S_OK;
        case DID_MONTH_OF_YEAR:
            assert(v->vt == VT_I4);
            g_rec.has_month = true;
            g_rec.month = v->lVal;
            return S_OK;
        case DID_DAY_OF_MONTH:
            assert(v->vt == VT_I4);
            assert(g_rec.has_month);
            g_rec.has_day = true;
            g_rec.day = v->lVal;
            return S_OK;
        default:
            break;
        }
    }
    return DISP_E_MEMBERNOTFOUND;
}

static IDispatchVtbl g_mock_vtbl = {
    .QueryInterface = mock_qi,
    .AddRef = mock_addref,
    .Release = mock_release,
    .GetTypeInfoCount = mock_type_count,
    .GetTypeInfo = mock_type_info,
    .GetIDsOfNames = mock_get_ids,
    .Invoke = mock_invoke,
};

static void run_create(int64_t year, uint64_t month, uint64_t day, uint64_t duration_min,
                       uint64_t recur_packed) {
    g_app = (MockDisp){ { &g_mock_vtbl }, MOCK_APP, 1u };
    g_session = (MockDisp){ { &g_mock_vtbl }, MOCK_SESSION, 1u };
    g_folder = (MockDisp){ { &g_mock_vtbl }, MOCK_FOLDER, 1u };
    g_item = (MockDisp){ { &g_mock_vtbl }, MOCK_ITEM, 1u };
    g_recur = (MockDisp){ { &g_mock_vtbl }, MOCK_RECUR, 1u };
    memset(&g_rec, 0, sizeof(g_rec));
    mock_app_ptr = &g_app.disp;

    wchar_t title[] = L"Budget review";
    SchedCreateJob job = {
        .host = 1u,
        .title = title,
        .year = year,
        .month = month,
        .day = day,
        .hour = 11u,
        .minute = 0u,
        .duration_min = duration_min,
        .recur_packed = recur_packed,
    };
    assert(sched_create_outlook(&job) == 0);
    assert(g_rec.saves == 1);
    assert(g_app.refs == 1u && g_session.refs == 1u && g_folder.refs == 1u &&
           g_item.refs == 1u && g_recur.refs == 1u);
    mock_app_ptr = NULL;
}

static void test_create_recurrence(void) {
    // Non-recurring event skips GetRecurrencePattern.
    run_create(2027, 5u, 31u, 60u, 0u);
    assert(!g_rec.got_recur);

    // Daily (1 -> 0), weekly (2 -> 1), monthly (3 -> 2).
    run_create(2027, 5u, 31u, 60u, 1u);
    assert(g_rec.has_type && g_rec.recur_type == 0l);
    assert(g_rec.has_start && g_rec.has_interval && g_rec.interval == 1l);
    assert(g_rec.has_no_end && g_rec.no_end && !g_rec.has_month && !g_rec.has_day);

    run_create(2027, 5u, 31u, 60u, 2u | (0x3eu << 8));
    assert(g_rec.has_type && g_rec.recur_type == 1l);
    assert(g_rec.has_interval && g_rec.interval == 1l);
    assert(g_rec.has_dow && g_rec.dow == 0x3el);

    run_create(2027, 5u, 31u, 60u, 3u);
    assert(g_rec.has_type && g_rec.recur_type == 2l);
    assert(g_rec.has_interval && g_rec.interval == 1l);
    assert(!g_rec.has_month && !g_rec.has_day);

    // Yearly (4 -> olRecursYearly = 5, not olRecursMonthNth = 3); leaves Interval at default.
    run_create(2027, 5u, 31u, 60u, 4u);
    assert(g_rec.has_type && g_rec.recur_type == 5l);
    assert(g_rec.has_start && !g_rec.has_interval);
    assert(g_rec.has_no_end && g_rec.no_end);
    assert(g_rec.has_month && g_rec.month == 5l);
    assert(g_rec.has_day && g_rec.day == 31l);

    // Yearly all-day leap-day event.
    run_create(2028, 2u, 29u, 0u, 4u | (1u << 16));
    assert(g_rec.has_type && g_rec.recur_type == 5l);
    assert(!g_rec.has_interval && g_rec.has_no_end && g_rec.no_end);
    assert(g_rec.has_month && g_rec.month == 2l);
    assert(g_rec.has_day && g_rec.day == 29l);
}

int main(void) {
    size_t len;
    // A closed calendar should leave the last good snapshot alone in the background.
    assert(sched_fetch_outlook(30, false, &len) == NULL);
    assert(len == 0 && lookups == 1 && launches == 0);

    // Explicit requests may try activation, and must tell the user when that fails.
    char *result = sched_fetch_outlook(30, true, &len);
    assert(result && strcmp(result, "STATUS\tunavailable\n") == 0);
    assert(len == strlen(result) && launches == 1);
    free(result);

    test_create_recurrence();
    return 0;
}
