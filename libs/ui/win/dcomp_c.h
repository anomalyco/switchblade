// Minimal pure-C23 COM vtable declarations for DirectComposition (dcomp.lib), matching Windows SDK
// <dcomp.h> on x86_64-pc-windows-msvc. Needed because older Windows SDK <dcomp.h> headers (such as
// 10.0.19041.0) are C++-only and do not provide C COBJMACROS bindings.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <unknwn.h>
#include <dxgi1_2.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BloodDCompDevice BloodDCompDevice;
typedef struct BloodDCompDesktopDevice BloodDCompDesktopDevice;
typedef struct BloodDCompSurfaceFactory BloodDCompSurfaceFactory;
typedef struct BloodDCompSurface BloodDCompSurface;
typedef struct BloodDCompTarget BloodDCompTarget;
typedef struct BloodDCompVisual BloodDCompVisual;
typedef struct BloodDCompEffectGroup BloodDCompEffectGroup;

typedef struct BloodDCompSurfaceVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(BloodDCompSurface *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(BloodDCompSurface *);
    ULONG   (STDMETHODCALLTYPE *Release)(BloodDCompSurface *);
    HRESULT (STDMETHODCALLTYPE *BeginDraw)(BloodDCompSurface *, const RECT *, REFIID, void **, POINT *);
    HRESULT (STDMETHODCALLTYPE *EndDraw)(BloodDCompSurface *);
    void   *slot5_suspend_draw;
    void   *slot6_resume_draw;
    void   *slot7_scroll;
} BloodDCompSurfaceVtbl;

struct BloodDCompSurface {
    const BloodDCompSurfaceVtbl *lpVtbl;
};

typedef struct BloodDCompSurfaceFactoryVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(BloodDCompSurfaceFactory *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(BloodDCompSurfaceFactory *);
    ULONG   (STDMETHODCALLTYPE *Release)(BloodDCompSurfaceFactory *);
    HRESULT (STDMETHODCALLTYPE *CreateSurface)(
        BloodDCompSurfaceFactory *, UINT, UINT, DXGI_FORMAT, DXGI_ALPHA_MODE, BloodDCompSurface **
    );
    void   *slot4_create_virtual_surface;
} BloodDCompSurfaceFactoryVtbl;

struct BloodDCompSurfaceFactory {
    const BloodDCompSurfaceFactoryVtbl *lpVtbl;
};

typedef struct BloodDCompDeviceVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(BloodDCompDevice *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(BloodDCompDevice *);
    ULONG   (STDMETHODCALLTYPE *Release)(BloodDCompDevice *);
    HRESULT (STDMETHODCALLTYPE *Commit)(BloodDCompDevice *);
    HRESULT (STDMETHODCALLTYPE *WaitForCommitCompletion)(BloodDCompDevice *);
    HRESULT (STDMETHODCALLTYPE *GetFrameStatistics)(BloodDCompDevice *, void *);
    HRESULT (STDMETHODCALLTYPE *CreateTargetForHwnd)(BloodDCompDevice *, HWND, BOOL, BloodDCompTarget **);
    HRESULT (STDMETHODCALLTYPE *CreateVisual)(BloodDCompDevice *, BloodDCompVisual **);
    HRESULT (STDMETHODCALLTYPE *CreateSurface)(
        BloodDCompDevice *, UINT, UINT, DXGI_FORMAT, DXGI_ALPHA_MODE, BloodDCompSurface **
    );
    void   *slot9_create_virtual_surface;
    void   *slot10_create_surface_from_handle;
    void   *slot11_create_surface_from_hwnd;
    void   *slot12_create_translate_transform;
    void   *slot13_create_scale_transform;
    void   *slot14_create_rotate_transform;
    void   *slot15_create_skew_transform;
    void   *slot16_create_matrix_transform;
    void   *slot17_create_transform_group;
    void   *slot18_create_translate_transform_3d;
    void   *slot19_create_scale_transform_3d;
    void   *slot20_create_rotate_transform_3d;
    void   *slot21_create_matrix_transform_3d;
    void   *slot22_create_transform_3d_group;
    HRESULT (STDMETHODCALLTYPE *CreateEffectGroup)(BloodDCompDevice *, BloodDCompEffectGroup **);
    void   *slot24_create_rectangle_clip;
    void   *slot25_create_animation;
    HRESULT (STDMETHODCALLTYPE *CheckDeviceState)(BloodDCompDevice *, BOOL *);
} BloodDCompDeviceVtbl;

struct BloodDCompDevice {
    const BloodDCompDeviceVtbl *lpVtbl;
};

// IDCompositionDesktopDevice inherits IDCompositionDevice2 (slots 0..23), adding desktop targets
// at slot 24. Created with DCompositionCreateDevice2(NULL, ...) so rendering devices attach via
// CreateSurfaceFactory and can be replaced on device loss or dropped on swapchain fallback.
typedef struct BloodDCompDesktopDeviceVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(BloodDCompDesktopDevice *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(BloodDCompDesktopDevice *);
    ULONG   (STDMETHODCALLTYPE *Release)(BloodDCompDesktopDevice *);
    HRESULT (STDMETHODCALLTYPE *Commit)(BloodDCompDesktopDevice *);
    HRESULT (STDMETHODCALLTYPE *WaitForCommitCompletion)(BloodDCompDesktopDevice *);
    HRESULT (STDMETHODCALLTYPE *GetFrameStatistics)(BloodDCompDesktopDevice *, void *);
    HRESULT (STDMETHODCALLTYPE *CreateVisual)(BloodDCompDesktopDevice *, BloodDCompVisual **);
    HRESULT (STDMETHODCALLTYPE *CreateSurfaceFactory)(
        BloodDCompDesktopDevice *, IUnknown *, BloodDCompSurfaceFactory **
    );
    HRESULT (STDMETHODCALLTYPE *CreateSurface)(
        BloodDCompDesktopDevice *, UINT, UINT, DXGI_FORMAT, DXGI_ALPHA_MODE, BloodDCompSurface **
    );
    void   *slot9_create_virtual_surface;
    void   *slot10_create_translate_transform;
    void   *slot11_create_scale_transform;
    void   *slot12_create_rotate_transform;
    void   *slot13_create_skew_transform;
    void   *slot14_create_matrix_transform;
    void   *slot15_create_transform_group;
    void   *slot16_create_translate_transform_3d;
    void   *slot17_create_scale_transform_3d;
    void   *slot18_create_rotate_transform_3d;
    void   *slot19_create_matrix_transform_3d;
    void   *slot20_create_transform_3d_group;
    HRESULT (STDMETHODCALLTYPE *CreateEffectGroup)(BloodDCompDesktopDevice *, BloodDCompEffectGroup **);
    void   *slot22_create_rectangle_clip;
    void   *slot23_create_animation;
    HRESULT (STDMETHODCALLTYPE *CreateTargetForHwnd)(BloodDCompDesktopDevice *, HWND, BOOL, BloodDCompTarget **);
} BloodDCompDesktopDeviceVtbl;

struct BloodDCompDesktopDevice {
    const BloodDCompDesktopDeviceVtbl *lpVtbl;
};

typedef struct BloodDCompTargetVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(BloodDCompTarget *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(BloodDCompTarget *);
    ULONG   (STDMETHODCALLTYPE *Release)(BloodDCompTarget *);
    HRESULT (STDMETHODCALLTYPE *SetRoot)(BloodDCompTarget *, BloodDCompVisual *);
} BloodDCompTargetVtbl;

struct BloodDCompTarget {
    const BloodDCompTargetVtbl *lpVtbl;
};

typedef struct BloodDCompVisualVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(BloodDCompVisual *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(BloodDCompVisual *);
    ULONG   (STDMETHODCALLTYPE *Release)(BloodDCompVisual *);
    void   *slot3_set_offset_x_0;
    void   *slot4_set_offset_x_1;
    void   *slot5_set_offset_y_0;
    void   *slot6_set_offset_y_1;
    void   *slot7_set_transform_0;
    void   *slot8_set_transform_1;
    void   *slot9_set_transform_parent;
    HRESULT (STDMETHODCALLTYPE *SetEffect)(BloodDCompVisual *, BloodDCompEffectGroup *);
    void   *slot11_set_interp_mode;
    void   *slot12_set_border_mode;
    void   *slot13_set_clip_0;
    void   *slot14_set_clip_1;
    HRESULT (STDMETHODCALLTYPE *SetContent)(BloodDCompVisual *, IUnknown *);
} BloodDCompVisualVtbl;

struct BloodDCompVisual {
    const BloodDCompVisualVtbl *lpVtbl;
};

// MSVC C++ ABI lays out overloaded virtual methods in reverse declaration order:
// dcomp.h declares SetOpacity(float) before SetOpacity(IDCompositionAnimation *),
// so slot 3 is the animation overload and slot 4 is SetOpacity(float).
typedef struct BloodDCompEffectGroupVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(BloodDCompEffectGroup *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(BloodDCompEffectGroup *);
    ULONG   (STDMETHODCALLTYPE *Release)(BloodDCompEffectGroup *);
    void   *slot3_set_opacity_animation;
    HRESULT (STDMETHODCALLTYPE *SetOpacity)(BloodDCompEffectGroup *, float);
    void   *slot5_set_transform_3d;
} BloodDCompEffectGroupVtbl;

struct BloodDCompEffectGroup {
    const BloodDCompEffectGroupVtbl *lpVtbl;
};

_Static_assert(offsetof(BloodDCompSurfaceVtbl, BeginDraw) == 3u * sizeof(void *), "IDCompositionSurface::BeginDraw slot");
_Static_assert(offsetof(BloodDCompSurfaceVtbl, EndDraw) == 4u * sizeof(void *), "IDCompositionSurface::EndDraw slot");
_Static_assert(offsetof(BloodDCompSurfaceFactoryVtbl, CreateSurface) == 3u * sizeof(void *), "IDCompositionSurfaceFactory::CreateSurface slot");
_Static_assert(offsetof(BloodDCompDeviceVtbl, Commit) == 3u * sizeof(void *), "IDCompositionDevice::Commit slot");
_Static_assert(offsetof(BloodDCompDeviceVtbl, WaitForCommitCompletion) == 4u * sizeof(void *), "IDCompositionDevice::WaitForCommitCompletion slot");
_Static_assert(offsetof(BloodDCompDeviceVtbl, CreateTargetForHwnd) == 6u * sizeof(void *), "IDCompositionDevice::CreateTargetForHwnd slot");
_Static_assert(offsetof(BloodDCompDeviceVtbl, CreateVisual) == 7u * sizeof(void *), "IDCompositionDevice::CreateVisual slot");
_Static_assert(offsetof(BloodDCompDeviceVtbl, CreateSurface) == 8u * sizeof(void *), "IDCompositionDevice::CreateSurface slot");
_Static_assert(offsetof(BloodDCompDeviceVtbl, CreateEffectGroup) == 23u * sizeof(void *), "IDCompositionDevice::CreateEffectGroup slot");
_Static_assert(offsetof(BloodDCompDeviceVtbl, CheckDeviceState) == 26u * sizeof(void *), "IDCompositionDevice::CheckDeviceState slot");
_Static_assert(offsetof(BloodDCompDesktopDeviceVtbl, Commit) == 3u * sizeof(void *), "IDCompositionDevice2::Commit slot");
_Static_assert(offsetof(BloodDCompDesktopDeviceVtbl, WaitForCommitCompletion) == 4u * sizeof(void *), "IDCompositionDevice2::WaitForCommitCompletion slot");
_Static_assert(offsetof(BloodDCompDesktopDeviceVtbl, CreateVisual) == 6u * sizeof(void *), "IDCompositionDevice2::CreateVisual slot");
_Static_assert(offsetof(BloodDCompDesktopDeviceVtbl, CreateSurfaceFactory) == 7u * sizeof(void *), "IDCompositionDevice2::CreateSurfaceFactory slot");
_Static_assert(offsetof(BloodDCompDesktopDeviceVtbl, CreateEffectGroup) == 21u * sizeof(void *), "IDCompositionDevice2::CreateEffectGroup slot");
_Static_assert(offsetof(BloodDCompDesktopDeviceVtbl, CreateTargetForHwnd) == 24u * sizeof(void *), "IDCompositionDesktopDevice::CreateTargetForHwnd slot");
_Static_assert(offsetof(BloodDCompTargetVtbl, SetRoot) == 3u * sizeof(void *), "IDCompositionTarget::SetRoot slot");
_Static_assert(offsetof(BloodDCompVisualVtbl, SetEffect) == 10u * sizeof(void *), "IDCompositionVisual::SetEffect slot");
_Static_assert(offsetof(BloodDCompVisualVtbl, SetContent) == 15u * sizeof(void *), "IDCompositionVisual::SetContent slot");
_Static_assert(offsetof(BloodDCompEffectGroupVtbl, SetOpacity) == 4u * sizeof(void *), "IDCompositionEffectGroup::SetOpacity(float) slot");

static const GUID DCOMP_IID_Device =
    { 0xC37EA93Au, 0xE7AAu, 0x450Du, { 0xB1u, 0x6Fu, 0x97u, 0x46u, 0xCBu, 0x04u, 0x07u, 0xF3u } };
static const GUID DCOMP_IID_DesktopDevice =
    { 0x5F4633FEu, 0x1E08u, 0x4CB8u, { 0x8Cu, 0x75u, 0xCEu, 0x24u, 0x33u, 0x3Fu, 0x56u, 0x02u } };

STDAPI DCompositionCreateDevice(IUnknown *dxgiDevice, REFIID iid, void **dcompositionDevice);
STDAPI DCompositionCreateDevice2(IUnknown *renderingDevice, REFIID iid, void **dcompositionDevice);

#ifdef __cplusplus
}
#endif
