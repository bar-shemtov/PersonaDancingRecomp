// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Checks for core/ps4_view_area.h: the image area of the game view and the 16:9 image in it, for the view
 * sizes and reserved regions measured in the iPhone Duo simulator (iOS 27.1, Xcode 27.1; logged by the
 * settings preview, local agent notes), the safe-area bands of the Duo, an iPhone Air
 * and an iPad in landscape, and negative inputs. Pure arithmetic: no game data.
 * Prints "PASS name" / "FAIL name: why" and "SUMMARY pass=N fail=M"; exits 1 on any failure.
 */
#include "ps4_view_area.h"

#include <math.h>
#include <stdio.h>

static int g_pass, g_fail;

static void check(const char *name, int ok, Ps4ViewRect area, Ps4ViewRect image) {
    if (ok) {
        printf("PASS %s\n", name);
        g_pass++;
    } else {
        printf("FAIL %s: area %.2f,%.2f %.2fx%.2f image %.2f,%.2f %.2fx%.2f\n", name, area.x, area.y, area.w, area.h,
               image.x, image.y, image.w, image.h);
        g_fail++;
    }
}

static int near(float a, float b) { return fabsf(a - b) < 0.01f; }

static int rect_is(Ps4ViewRect r, float x, float y, float w, float h) {
    return near(r.x, x) && near(r.y, y) && near(r.w, w) && near(r.h, h);
}

static int overlaps(Ps4ViewRect a, Ps4ViewRect b) {
    return !ps4_view_rect_empty(ps4_view_intersect(a, b));
}

static void choose(float w, float h, const Ps4ViewRect *regions, const Ps4ViewRegionKind *kinds, int count,
                   Ps4ViewRect *area, Ps4ViewRect *image) {
    *area = ps4_view_area_choose(w, h, regions, kinds, count, PS4_VIEW_IMAGE_ASPECT);
    *image = ps4_view_fit(*area, PS4_VIEW_IMAGE_ASPECT);
}

int main(void) {
    Ps4ViewRect area, image;

    // iPhone Duo closed (outer display), landscape: 678x466 pt, the camera's occlusion regions in the top-left
    // corner. Without regions the image (678x381.4) is centred at y 42.3 and the camera covers its corner.
    const Ps4ViewRect outer[] = {{29, 29, 37, 37}, {0, 0, 84, 82}};
    const Ps4ViewRegionKind occ2[] = {PS4_VIEW_REGION_OCCLUSION, PS4_VIEW_REGION_OCCLUSION};
    choose(678, 466, NULL, NULL, 0, &area, &image);
    check("Duo outer, no regions: full-width image centred (the camera would cover it)",
          rect_is(image, 0, 42.3125f, 678, 381.375f) && overlaps(image, outer[1]), area, image);
    choose(678, 466, outer, occ2, 2, &area, &image);
    check("Duo outer, camera regions: area below the camera, image keeps its full width",
          rect_is(area, 0, 82, 678, 384) && near(image.w, 678) && !overlaps(image, outer[0]) &&
              !overlaps(image, outer[1]),
          area, image);

    // iPhone Duo open (inner display), landscape 951x669 pt, flat: no region; the image is 951x535 at y 67.
    choose(951, 669, NULL, NULL, 0, &area, &image);
    check("Duo inner, flat: 951x535 image letterboxed by 67 pt", rect_is(image, 0, (669 - 951 * 9.f / 16.f) / 2, 951, 951 * 9.f / 16.f), area,
          image);

    // Book posture (measured: division 456,0 40x669 at a 128 degree hinge): one side would hold a 456 pt wide
    // image, less than 3/4 of 951, so the image spans the fold.
    const Ps4ViewRect book[] = {{456, 0, 40, 669}};
    const Ps4ViewRegionKind div1[] = {PS4_VIEW_REGION_DIVISION};
    choose(951, 669, book, div1, 1, &area, &image);
    check("Duo book posture: the image spans the fold (a side is too narrow)", rect_is(area, 0, 0, 951, 669), area,
          image);

    // Tabletop posture in portrait (synthetic: 669x951 with a horizontal fold band of the measured 40 pt width
    // at the middle): the upper half holds the same 669 pt wide image, so the image moves above the fold.
    const Ps4ViewRect table[] = {{0, 455.5f, 669, 40}};
    choose(669, 951, table, div1, 1, &area, &image);
    check("Duo tabletop (portrait): the image goes above the fold at full width",
          rect_is(area, 0, 0, 669, 455.5f) && near(image.w, 669) && !overlaps(image, table[0]), area, image);

    // A vertical fold band in a portrait view (one side 314.5 pt wide): too narrow, the image spans it.
    const Ps4ViewRect narrow[] = {{314.5f, 0, 40, 951}};
    choose(669, 951, narrow, div1, 1, &area, &image);
    check("vertical fold in a portrait view: spans (a side is too narrow)", rect_is(area, 0, 0, 669, 951), area, image);

    // Equal halves of a wide view where a half still holds a large image: the left one (tie order).
    const Ps4ViewRect wide_fold[] = {{995, 0, 10, 600}};
    choose(2000, 600, wide_fold, div1, 1, &area, &image);
    check("tie between equal sides: the left side", rect_is(area, 0, 0, 995, 600) && !overlaps(image, wide_fold[0]),
          area, image);

    // A fold of zero width (an inactive division if the host passed one) or a region outside the image: no change.
    const Ps4ViewRect flat[] = {{475.5f, 0, 0, 669}};
    choose(951, 669, flat, div1, 1, &area, &image);
    check("zero-width division: no change", rect_is(area, 0, 0, 951, 669), area, image);
    const Ps4ViewRect corner[] = {{0, 0, 60, 60}};
    const Ps4ViewRegionKind occ1[] = {PS4_VIEW_REGION_OCCLUSION};
    choose(951, 669, corner, occ1, 1, &area, &image);
    check("occlusion inside a letterbox bar: no change", rect_is(area, 0, 0, 951, 669), area, image);

    // Division first, then a camera in the chosen half: both avoided.
    const Ps4ViewRect both[] = {{0, 455.5f, 669, 40}, {300, 0, 69, 50}};
    const Ps4ViewRegionKind both_kinds[] = {PS4_VIEW_REGION_DIVISION, PS4_VIEW_REGION_OCCLUSION};
    choose(669, 951, both, both_kinds, 2, &area, &image);
    check("fold then camera: the image avoids both", !overlaps(image, both[0]) && !overlaps(image, both[1]) &&
                                                         image.w > 600,
          area, image);

    // Safe-area bands (ps4_view_safe_area_bands). iPhone Duo closed, landscape: insets t 82 l 0 b 34 r 0 (measured).
    // Only the 82 pt band counts; avoiding it gives the same area as the camera's reserved regions.
    Ps4ViewRect bands[4];
    Ps4ViewRegionKind band_kinds[4];
    int n = ps4_view_safe_area_bands(678, 466, 82, 0, 34, 0, bands, band_kinds, 4);
    choose(678, 466, bands, band_kinds, n, &area, &image);
    check("Duo outer, safe-area band of 82 pt (camera regions not reported): same area as with them",
          n == 1 && rect_is(bands[0], 0, 0, 678, 82) && rect_is(area, 0, 82, 678, 384), area, image);
    // Rotated by 180 degrees (measured: t 0 b 82): the band is at the bottom, the image goes above it.
    n = ps4_view_safe_area_bands(678, 466, 0, 0, 82, 0, bands, band_kinds, 4);
    choose(678, 466, bands, band_kinds, n, &area, &image);
    check("Duo outer rotated, band at the bottom: the image goes above it",
          n == 1 && rect_is(area, 0, 0, 678, 384) && near(image.w, 678), area, image);
    // iPhone Air in landscape (912x420 pt; insets about l 62 r 62 b 21): the side bands lie in the pillarbox
    // bars, the home indicator's 21 pt is not a band: the centred 746.7x420 image does not move.
    n = ps4_view_safe_area_bands(912, 420, 0, 62, 21, 62, bands, band_kinds, 4);
    choose(912, 420, bands, band_kinds, n, &area, &image);
    check("iPhone Air landscape: side bands only, the image does not move",
          n == 2 && rect_is(image, (912 - 420 * 16.f / 9.f) / 2, 0, 420 * 16.f / 9.f, 420), area, image);
    // iPad Pro 11-inch in landscape (1210x834 pt; inset b 20): no band, no change.
    n = ps4_view_safe_area_bands(1210, 834, 0, 0, 20, 0, bands, band_kinds, 4);
    check("iPad landscape: the home indicator inset is no band", n == 0, area, image);
    // Duo inner, flat (t 0 b 34): no band.
    n = ps4_view_safe_area_bands(951, 669, 0, 0, 34, 0, bands, band_kinds, 4);
    check("Duo inner: no band", n == 0, area, image);
    // An asymmetric side band that reaches the image (a 678x466 view with a 59 pt right band... 0 pt is no band,
    // 59 pt is): the image stays clear of it.
    n = ps4_view_safe_area_bands(678, 466, 0, 0, 0, 59, bands, band_kinds, 4);
    choose(678, 466, bands, band_kinds, n, &area, &image);
    check("asymmetric side band: the image stays clear of it", n == 1 && image.x + image.w <= 678 - 59 + 0.01f, area,
          image);
    check("bands: max limits the count", ps4_view_safe_area_bands(100, 100, 50, 50, 50, 50, bands, band_kinds, 2) == 2,
          area, image);

    // Negative inputs: an empty view, insets wider than the view, a region covering everything.
    choose(0, 0, NULL, NULL, 0, &area, &image);
    check("empty view: empty image", ps4_view_rect_empty(image), area, image);
    n = ps4_view_safe_area_bands(100, 100, 0, 60, 0, 60, bands, band_kinds, 4);
    choose(100, 100, bands, band_kinds, n, &area, &image);
    check("overlapping bands covering the view: still an image inside the view",
          !ps4_view_rect_empty(image) && image.x >= 0 && image.x + image.w <= 100.01f, area, image);
    const Ps4ViewRect all[] = {{-10, -10, 1000, 1000}};
    choose(951, 669, all, occ1, 1, &area, &image);
    check("a region over the whole view: unchanged (nothing to avoid it with)", rect_is(area, 0, 0, 951, 669), area,
          image);

    // Where a card or dialog goes (ps4_view_panel_area): the whole safe area without a fold, else one side of it.
    const Ps4ViewRect safe = {0, 0, 951, 635};
    area = ps4_view_panel_area(safe, NULL, NULL, 0);
    check("panel: no region, the safe area", rect_is(area, 0, 0, 951, 635), area, image);
    area = ps4_view_panel_area(safe, corner, occ1, 1);
    check("panel: a camera region does not move it", rect_is(area, 0, 0, 951, 635), area, image);
    area = ps4_view_panel_area(safe, book, div1, 1);
    check("panel: book posture, the trailing half", rect_is(area, 496, 0, 455, 635), area, image);
    area = ps4_view_panel_area((Ps4ViewRect){0, 0, 669, 917}, table, div1, 1);
    check("panel: tabletop, the lower half", rect_is(area, 0, 495.5f, 669, 421.5f), area, image);
    const Ps4ViewRect edge[] = {{911, 0, 40, 669}};
    area = ps4_view_panel_area(safe, edge, div1, 1);
    check("panel: nothing beyond the fold, unchanged", rect_is(area, 0, 0, 951, 635), area, image);

    // On-screen controls under the picture (ps4_view_controls_split).
    Ps4ViewRect controls = {0};
#define SPLIT(w, h, regions, kinds, count, bottom) \
    ps4_view_controls_split(w, h, regions, kinds, count, bottom, PS4_VIEW_IMAGE_ASPECT, &area, &controls)
    const Ps4ViewRect inner = {0, 0, 669, 951};
    const Ps4ViewRect gap = ps4_view_portrait_division(inner, NULL, 0);
    const int flat_split = SPLIT(669, 951, &gap, div1, 1, 34);
    check("Duo flat portrait: reserve the centre even before a hinge update",
          rect_is(gap, 0, 455.5f, 669, 40) && flat_split &&
              rect_is(area, 0, 0, 669, 455.5f) && rect_is(controls, 0, 495.5f, 669, 421.5f), area, controls);
    check("Duo portrait with gamepad: image stays in upper half",
          rect_is(ps4_view_area_choose(669, 951, &gap, div1, 1, PS4_VIEW_IMAGE_ASPECT), 0, 0, 669, 455.5f),
          area, controls);
    const Ps4ViewRect offset = {0, 431, 669, 68};
    const int folded_split = SPLIT(669, 951, &offset, div1, 1, 34);
    check("Duo partially folded: actual division takes priority",
          ps4_view_rect_empty(ps4_view_portrait_division(inner, div1, 1)) &&
              folded_split && near(area.h, 431) && near(controls.y, 499), area, controls);
    check("no artificial division on outer display or in landscape",
          ps4_view_rect_empty(ps4_view_portrait_division((Ps4ViewRect){0, 0, 466, 678}, NULL, 0)) &&
              ps4_view_rect_empty(ps4_view_portrait_division((Ps4ViewRect){0, 0, 951, 669}, NULL, 0)), area, controls);
    check("controls: tabletop, picture above the fold, controls below it",
          SPLIT(669, 951, table, div1, 1, 34) && rect_is(area, 0, 0, 669, 455.5f) &&
              rect_is(controls, 0, 495.5f, 669, 421.5f),
          area, controls);
    check("controls: upright, picture on top, controls under it",
          SPLIT(669, 951, NULL, NULL, 0, 34) && rect_is(area, 0, 0, 669, 669 * 9.f / 16.f) &&
              rect_is(controls, 0, 669 * 9.f / 16.f, 669, 917 - 669 * 9.f / 16.f),
          area, controls);
    const Ps4ViewRect top_band[] = {{0, 0, 420, 59}};
    check("controls: upright with a top band, the picture starts below it",
          SPLIT(420, 912, top_band, occ1, 1, 34) && near(area.y, 59) && near(controls.y, 59 + 420 * 9.f / 16.f), area,
          controls);
    area = controls = (Ps4ViewRect){1, 2, 3, 4};
    check("controls: landscape, none, outputs untouched",
          !SPLIT(951, 669, NULL, NULL, 0, 34) && rect_is(area, 1, 2, 3, 4) && rect_is(controls, 1, 2, 3, 4), area,
          controls);
    check("controls: book posture, none", !SPLIT(951, 669, book, div1, 1, 34), area, controls);
    check("controls: vertical fold in an upright view, none", !SPLIT(669, 951, narrow, div1, 1, 34), area, controls);
    check("controls: nearly square view, too little room", !SPLIT(600, 520, NULL, NULL, 0, 34), area, controls);
    check("controls: narrower than the pad needs, none", !SPLIT(300, 900, NULL, NULL, 0, 0), area, controls);
#undef SPLIT

    printf("SUMMARY pass=%d fail=%d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
