// clang -std=c23 -Wall -Wextra -Werror tests/schedule_win_test.c -lole32 -loleaut32 -luuid -o .build/schedule_win_test.exe
// Exercise the COM activation boundary and Outlook fetch filtering without opening Outlook.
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
static IUnknown *mock_active_app;

static HRESULT mock_get_active_object(IUnknown **out) {
    ++lookups;
    if (!mock_active_app) return MK_E_UNAVAILABLE;
    (void)mock_active_app->lpVtbl->AddRef(mock_active_app);
    *out = mock_active_app;
    return S_OK;
}

#define CLSIDFromProgID(name, out) (*(out) = CLSID_NULL, S_OK)
#define GetActiveObject(id, reserved, out) mock_get_active_object(out)
#define CoCreateInstance(id, outer, context, iid, out) (++launches, REGDB_E_CLASSNOTREG)
#include "../libs/switchblade_host/win/schedule_win.c"

uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)host; (void)kind; (void)mods; (void)a; (void)b;
    assert(0);
    return 0;
}

typedef enum {
    MOCK_APP = 1,
    MOCK_SESSION,
    MOCK_FOLDER,
    MOCK_ITEMS,
    MOCK_RANGE,
    MOCK_APPT,
} MockKind;

enum {
    DID_SESSION = 1,
    DID_GET_DEFAULT_FOLDER,
    DID_NAME,
    DID_ITEMS,
    DID_SORT,
    DID_INCLUDE_RECURRENCES,
    DID_RESTRICT,
    DID_GET_FIRST,
    DID_GET_NEXT,
    DID_CLASS,
    DID_MEETING_STATUS,
    DID_START,
    DID_END,
    DID_ALL_DAY,
    DID_SUBJECT,
    DID_LOCATION,
    DID_BODY,
};

typedef struct {
    const wchar_t *subject;
    long meeting_status;
    double start_date;
    double end_date;
    bool all_day;
} MockApptSpec;

typedef struct {
    IDispatch disp;
    MockKind kind;
    long refs;
    const MockApptSpec *appt;
} MockDisp;

#define MOCK_MAX_APPTS 16

static MockDisp mock_app;
static MockDisp mock_session;
static MockDisp mock_folder;
static MockDisp mock_items;
static MockDisp mock_range;
static MockDisp mock_appts[MOCK_MAX_APPTS];
static size_t mock_appt_count;
static MockDisp *mock_filtered[MOCK_MAX_APPTS];
static size_t mock_filtered_count;
static size_t mock_range_cursor;
static double mock_window_from;
static double mock_window_to;
static int mock_op_seq;
static int mock_sort_seq;
static int mock_recur_seq;
static int mock_restrict_seq;
static wchar_t mock_filter[320];

static void mock_set_disp(VARIANT *out, MockDisp *target) {
    V_VT(out) = VT_DISPATCH;
    V_DISPATCH(out) = &target->disp;
    (void)target->disp.lpVtbl->AddRef(&target->disp);
}

static HRESULT STDMETHODCALLTYPE mock_qi(IDispatch *self, REFIID riid, void **ppv) {
    if (!ppv) return E_POINTER;
    if (memcmp(riid, &IID_IDispatch, sizeof(IID)) == 0 ||
        memcmp(riid, &IID_IUnknown, sizeof(IID)) == 0) {
        *ppv = self;
        (void)self->lpVtbl->AddRef(self);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE mock_add_ref(IDispatch *self) {
    MockDisp *m = (MockDisp *)self;
    return (ULONG)++m->refs;
}

static ULONG STDMETHODCALLTYPE mock_release(IDispatch *self) {
    MockDisp *m = (MockDisp *)self;
    assert(m->refs > 0);
    return (ULONG)--m->refs;
}

static HRESULT STDMETHODCALLTYPE mock_get_type_info_count(IDispatch *self, UINT *count) {
    (void)self;
    if (count) *count = 0u;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE mock_get_type_info(IDispatch *self, UINT idx, LCID lcid,
                                                    ITypeInfo **info) {
    (void)self; (void)idx; (void)lcid;
    if (info) *info = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE mock_get_ids(IDispatch *self, REFIID riid, LPOLESTR *names,
                                              UINT count, LCID lcid, DISPID *ids) {
    (void)self; (void)riid; (void)lcid;
    if (count != 1u || !names || !names[0] || !ids) return E_INVALIDARG;
    static const struct { const wchar_t *name; DISPID id; } table[] = {
        { L"Session", DID_SESSION },
        { L"GetDefaultFolder", DID_GET_DEFAULT_FOLDER },
        { L"Name", DID_NAME },
        { L"Items", DID_ITEMS },
        { L"Sort", DID_SORT },
        { L"IncludeRecurrences", DID_INCLUDE_RECURRENCES },
        { L"Restrict", DID_RESTRICT },
        { L"GetFirst", DID_GET_FIRST },
        { L"GetNext", DID_GET_NEXT },
        { L"Class", DID_CLASS },
        { L"MeetingStatus", DID_MEETING_STATUS },
        { L"Start", DID_START },
        { L"End", DID_END },
        { L"AllDayEvent", DID_ALL_DAY },
        { L"Subject", DID_SUBJECT },
        { L"Location", DID_LOCATION },
        { L"Body", DID_BODY },
    };
    for (size_t i = 0u; i < sizeof(table) / sizeof(table[0]); i++) {
        if (wcscmp(names[0], table[i].name) == 0) {
            ids[0] = table[i].id;
            return S_OK;
        }
    }
    return DISP_E_UNKNOWNNAME;
}

static HRESULT STDMETHODCALLTYPE mock_invoke(IDispatch *self, DISPID id, REFIID riid, LCID lcid,
                                             WORD flags, DISPPARAMS *dp, VARIANT *out,
                                             EXCEPINFO *ex, UINT *arg_err) {
    (void)riid; (void)lcid; (void)ex; (void)arg_err;
    MockDisp *m = (MockDisp *)self;
    if (m->kind == MOCK_APP && id == DID_SESSION && out) {
        mock_set_disp(out, &mock_session);
        return S_OK;
    }
    if (m->kind == MOCK_SESSION && id == DID_GET_DEFAULT_FOLDER && out && dp && dp->cArgs == 1u) {
        assert(V_VT(&dp->rgvarg[0]) == VT_I4 && V_I4(&dp->rgvarg[0]) == OL_FOLDER_CALENDAR);
        mock_set_disp(out, &mock_folder);
        return S_OK;
    }
    if (m->kind == MOCK_FOLDER && id == DID_NAME && out) {
        V_VT(out) = VT_BSTR;
        V_BSTR(out) = SysAllocString(L"Calendar");
        return S_OK;
    }
    if (m->kind == MOCK_FOLDER && id == DID_ITEMS && out) {
        mock_set_disp(out, &mock_items);
        return S_OK;
    }
    if ((m->kind == MOCK_ITEMS || m->kind == MOCK_RANGE) && id == DID_SORT) {
        assert(dp && dp->cArgs == 1u && V_VT(&dp->rgvarg[0]) == VT_BSTR);
        assert(wcscmp(V_BSTR(&dp->rgvarg[0]), L"[Start]") == 0);
        if (m->kind == MOCK_ITEMS) mock_sort_seq = ++mock_op_seq;
        return S_OK;
    }
    if ((m->kind == MOCK_ITEMS || m->kind == MOCK_RANGE) && id == DID_INCLUDE_RECURRENCES &&
        (flags & DISPATCH_PROPERTYPUT) != 0) {
        assert(dp && dp->cArgs == 1u && V_VT(&dp->rgvarg[0]) == VT_BOOL);
        assert(V_BOOL(&dp->rgvarg[0]) == VARIANT_TRUE);
        if (m->kind == MOCK_ITEMS) mock_recur_seq = ++mock_op_seq;
        return S_OK;
    }
    if (m->kind == MOCK_ITEMS && id == DID_RESTRICT && out && dp && dp->cArgs == 1u &&
        V_VT(&dp->rgvarg[0]) == VT_BSTR && V_BSTR(&dp->rgvarg[0])) {
        const wchar_t *f = V_BSTR(&dp->rgvarg[0]);
        size_t flen = wcslen(f);
        assert(flen < sizeof(mock_filter) / sizeof(mock_filter[0]));
        memcpy(mock_filter, f, (flen + 1u) * sizeof(wchar_t));
        mock_restrict_seq = ++mock_op_seq;
        bool overlap = wcsncmp(f, L"[Start] <= '", 12u) == 0 &&
                       wcsstr(f, L"' AND [End] >= '") != NULL;
        bool start_only = !overlap && wcsncmp(f, L"[Start] >= '", 12u) == 0;
        if (!overlap && !start_only) return E_FAIL;
        mock_filtered_count = 0u;
        for (size_t i = 0u; i < mock_appt_count; i++) {
            const MockApptSpec *a = mock_appts[i].appt;
            bool match = overlap
                ? (a->start_date <= mock_window_to && a->end_date >= mock_window_from)
                : (a->start_date >= mock_window_from);
            if (match) mock_filtered[mock_filtered_count++] = &mock_appts[i];
        }
        mock_range_cursor = 0u;
        mock_set_disp(out, &mock_range);
        return S_OK;
    }
    if (m->kind == MOCK_RANGE && (id == DID_GET_FIRST || id == DID_GET_NEXT) && out) {
        if (id == DID_GET_FIRST) mock_range_cursor = 0u;
        if (mock_range_cursor >= mock_filtered_count) {
            V_VT(out) = VT_EMPTY;
            return S_OK;
        }
        mock_set_disp(out, mock_filtered[mock_range_cursor++]);
        return S_OK;
    }
    if (m->kind == MOCK_APPT && m->appt && out) {
        const MockApptSpec *a = m->appt;
        switch (id) {
            case DID_CLASS:
                V_VT(out) = VT_I4;
                V_I4(out) = OL_APPOINTMENT_CLASS;
                return S_OK;
            case DID_MEETING_STATUS:
                V_VT(out) = VT_I4;
                V_I4(out) = a->meeting_status;
                return S_OK;
            case DID_START:
                V_VT(out) = VT_DATE;
                V_DATE(out) = a->start_date;
                return S_OK;
            case DID_END:
                V_VT(out) = VT_DATE;
                V_DATE(out) = a->end_date;
                return S_OK;
            case DID_ALL_DAY:
                V_VT(out) = VT_BOOL;
                V_BOOL(out) = a->all_day ? VARIANT_TRUE : VARIANT_FALSE;
                return S_OK;
            case DID_SUBJECT:
                V_VT(out) = VT_BSTR;
                V_BSTR(out) = SysAllocString(a->subject);
                return S_OK;
            case DID_LOCATION:
            case DID_BODY:
                V_VT(out) = VT_BSTR;
                V_BSTR(out) = SysAllocString(L"");
                return S_OK;
            default:
                break;
        }
    }
    return DISP_E_MEMBERNOTFOUND;
}

static IDispatchVtbl mock_vtbl = {
    .QueryInterface = mock_qi,
    .AddRef = mock_add_ref,
    .Release = mock_release,
    .GetTypeInfoCount = mock_get_type_info_count,
    .GetTypeInfo = mock_get_type_info,
    .GetIDsOfNames = mock_get_ids,
    .Invoke = mock_invoke,
};

static void test_make_restrict_bounds(void) {
    static const uint64_t k_day_ticks = 864000000000ull;
    SYSTEMTIME before;
    GetLocalTime(&before);
    before.wHour = 0;
    before.wMinute = 0;
    before.wSecond = 0;
    before.wMilliseconds = 0;

    wchar_t filter[320];
    assert(sched_make_restrict(30u, filter, 320u));
    assert(wcsncmp(filter, L"[Start] <= '", 12u) == 0);
    assert(wcsstr(filter, L"' AND [End] >= '") != NULL);
    assert(wcsstr(filter, L"[Start] >=") == NULL);

    SYSTEMTIME after;
    GetLocalTime(&after);
    if (before.wYear == after.wYear && before.wMonth == after.wMonth &&
        before.wDay == after.wDay) {
        FILETIME ft;
        assert(SystemTimeToFileTime(&before, &ft));
        ULARGE_INTEGER u;
        u.LowPart = ft.dwLowDateTime;
        u.HighPart = ft.dwHighDateTime;
        wchar_t fd[80], fc[40], td[80], tc[40], expected[320];
        assert(sched_format_local_bound(u.QuadPart - k_day_ticks, fd, 80, fc, 40));
        assert(sched_format_local_bound(u.QuadPart + 32u * k_day_ticks, td, 80, tc, 40));
        int n = swprintf(expected, 320u, L"[Start] <= '%ls %ls' AND [End] >= '%ls %ls'",
                         td, tc, fd, fc);
        assert(n > 0 && wcscmp(filter, expected) == 0);

        wchar_t capped[320], over[320];
        assert(sched_make_restrict(SCHED_MAX_DAYS, capped, 320u));
        assert(sched_make_restrict(SCHED_MAX_DAYS + 500u, over, 320u));
        assert(wcscmp(capped, over) == 0);
    }

    wchar_t tiny[8];
    assert(!sched_make_restrict(30u, tiny, 8u));
}

static void test_fetch_skips_canceled_and_keeps_ongoing(void) {
    SYSTEMTIME today;
    GetLocalTime(&today);
    today.wHour = 0;
    today.wMinute = 0;
    today.wSecond = 0;
    today.wMilliseconds = 0;
    double midnight = 0.0;
    assert(SystemTimeToVariantTime(&today, &midnight));

    const uint64_t days = 30u;
    mock_window_from = midnight - 1.0;
    mock_window_to = midnight + (double)(days + 2u);

    const MockApptSpec specs[] = {
        // #662: multi-day ongoing event started 2 days ago, control, past, and beyond horizon.
        { L"EndedEarly", 0, midnight - 3.5, midnight - 1.5, false },
        { L"Workshop", 0, midnight - 1.5, midnight + 2.5, false },
        { L"Control", 0, midnight - 0.5, midnight + 1.5, false },
        // #659: every OlMeetingStatus value (0, 1, 3 kept; 5 and 7 skipped).
        { L"Solo", 0, midnight + 1.5, midnight + 1.5 + 0.5 / 24.0, false },
        { L"Organized", 1, midnight + 1.5, midnight + 1.5 + 0.5 / 24.0, false },
        { L"ActiveInvite", 3, midnight + 1.5, midnight + 1.5 + 0.5 / 24.0, false },
        { L"CanceledByOrg", 5, midnight + 1.5, midnight + 1.5 + 0.5 / 24.0, false },
        { L"CanceledInvite", 7, midnight + 1.5, midnight + 1.5 + 0.5 / 24.0, false },
        { L"BeyondHorizon", 0, midnight + 40.5, midnight + 40.5 + 1.0 / 24.0, false },
    };

    mock_app = (MockDisp){ .disp = { &mock_vtbl }, .kind = MOCK_APP };
    mock_session = (MockDisp){ .disp = { &mock_vtbl }, .kind = MOCK_SESSION };
    mock_folder = (MockDisp){ .disp = { &mock_vtbl }, .kind = MOCK_FOLDER };
    mock_items = (MockDisp){ .disp = { &mock_vtbl }, .kind = MOCK_ITEMS };
    mock_range = (MockDisp){ .disp = { &mock_vtbl }, .kind = MOCK_RANGE };
    mock_appt_count = sizeof(specs) / sizeof(specs[0]);
    for (size_t i = 0u; i < mock_appt_count; i++) {
        mock_appts[i] = (MockDisp){ .disp = { &mock_vtbl }, .kind = MOCK_APPT, .appt = &specs[i] };
    }
    mock_op_seq = 0;
    mock_sort_seq = 0;
    mock_recur_seq = 0;
    mock_restrict_seq = 0;
    mock_filter[0] = 0;

    mock_active_app = (IUnknown *)&mock_app.disp;
    size_t len = 0u;
    char *tsv = sched_fetch_outlook(days, false, &len);
    mock_active_app = NULL;

    assert(tsv && len == strlen(tsv));
    assert(strncmp(tsv, "STATUS\tok\n", 10u) == 0);
    // Outlook requires Sort("[Start]") -> IncludeRecurrences = true -> Restrict(filter).
    assert(mock_sort_seq > 0 && mock_sort_seq < mock_recur_seq &&
           mock_recur_seq < mock_restrict_seq);
    assert(wcsncmp(mock_filter, L"[Start] <= '", 12u) == 0);
    assert(wcsstr(mock_filter, L"' AND [End] >= '") != NULL);

    assert(strstr(tsv, "\tWorkshop\t") != NULL);
    assert(strstr(tsv, "\tControl\t") != NULL);
    assert(strstr(tsv, "\tEndedEarly\t") == NULL);
    assert(strstr(tsv, "\tBeyondHorizon\t") == NULL);

    assert(strstr(tsv, "\tSolo\t") != NULL);
    assert(strstr(tsv, "\tOrganized\t") != NULL);
    assert(strstr(tsv, "\tActiveInvite\t") != NULL);
    assert(strstr(tsv, "\tCanceledByOrg\t") == NULL);
    assert(strstr(tsv, "\tCanceledInvite\t") == NULL);

    free(tsv);

    assert(mock_app.refs == 0 && mock_session.refs == 0 && mock_folder.refs == 0);
    assert(mock_items.refs == 0 && mock_range.refs == 0);
    for (size_t i = 0u; i < mock_appt_count; i++) {
        assert(mock_appts[i].refs == 0);
    }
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

    test_make_restrict_bounds();
    test_fetch_skips_canceled_and_keeps_ongoing();
    return 0;
}
