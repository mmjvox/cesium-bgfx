/* The C99 API (include/cesium_bgfx/c_api.h): compiled as strict C99, drives an offscreen viewer. */
#include <cesium_bgfx/c_api.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures = 0;
#define CHECK(cond, what)                                   \
    do {                                                    \
        if (!(cond)) {                                      \
            fprintf(stderr, "FAIL: %s (%s)\n", what, cb_last_error()); \
            ++failures;                                     \
        }                                                   \
    } while (0)

int main(int argc, char** argv) {
    char url[1024], png[1024];
    const char* tileset = argc > 1 ? argv[1] : "tileset.json";
    const char* dir = argc > 2 ? argv[2] : ".";
    snprintf(url, sizeof url, "file://%s", tileset);
    snprintf(png, sizeof png, "%s/c_api.png", dir);

    CHECK(cb_api_version() == CB_API_VERSION, "api version");
    CHECK(strlen(cb_library_version()) > 0, "library version");

    /* Configuration by key. */
    cb_config* config = cb_config_create();
    CHECK(config != NULL, "config");
    CHECK(cb_config_set_number(config, "display.width", 320) == CB_OK, "set width");
    CHECK(cb_config_set_number(config, "quality.msaaSamples", 1) == CB_OK, "set msaa");
    CHECK(cb_config_set_bool(config, "display.vsync", 0) == CB_OK, "set vsync");
    CHECK(cb_config_set_string(config, "source.tilesetUrl", url) == CB_OK, "set url");
    CHECK(cb_config_set_number(config, "camera.longitudeDeg", -122.395) == CB_OK, "set lon");
    CHECK(cb_config_set_number(config, "camera.latitudeDeg", 37.783) == CB_OK, "set lat");
    CHECK(cb_config_set_number(config, "camera.distance", 1800) == CB_OK, "set distance");
    CHECK(cb_config_set_number(config, "camera.pitchDeg", -35) == CB_OK, "set pitch");
    CHECK(cb_config_set_bool(config, "clouds.enabled", 0) == CB_OK, "clouds off");
    CHECK(cb_config_set_number(config, "no.such.key", 1) == CB_INVALID_ARGUMENT, "a bad key is rejected");
    CHECK(strstr(cb_last_error(), "no.such.key") != NULL, "the error names the key");
    CHECK(cb_config_set_string(config, "display.width", "x") == CB_INVALID_ARGUMENT, "a number key is not a string");
    {
        double width = 0;
        const char* text = NULL;
        CHECK(cb_config_get_number(config, "display.width", &width) == CB_OK && width == 320, "get width");
        CHECK(cb_config_get_string(config, "source.tilesetUrl", &text) == CB_OK && strcmp(text, url) == 0, "get url");
        CHECK(strstr(cb_config_keys(), "shadows.enabled bool") != NULL, "key list");
    }

    /* Pure measurements. */
    {
        cb_lonlatheight a = {10.0, 45.0, 0.0}, b = {10.0, 45.0, 100.0};
        cb_distance d;
        cb_lonlatheight ring[4] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
        double area = cb_polygon_area_geodesic(ring, 4);
        CHECK(cb_measure_distance(a, b, &d) == CB_OK, "measure");
        CHECK(fabs(d.straight_m - 100.0) < 1e-6 && fabs(d.vertical_m - 100.0) < 1e-9 && d.horizontal_m < 1e-6, "vertical distance");
        CHECK(fabs(area - 12308.78e6) < 12308.78e6 * 0.002, "geodesic area");
    }

    /* A viewer without the GPU must still reject bad arguments. */
    CHECK(cb_viewer_create(NULL, NULL) == NULL, "create without arguments fails");
    CHECK(cb_viewer_create_offscreen(config, 0, 0) == NULL, "zero size fails");

    cb_viewer* viewer = cb_viewer_create_offscreen(config, 320, 200);
    CHECK(viewer != NULL, "create offscreen viewer");
    if (!viewer) return 1;
    if (cb_viewer_initialize(viewer) != CB_OK) {
        fprintf(stderr, "SKIP: no headless renderer available\n");
        cb_viewer_destroy(viewer);
        cb_config_destroy(config);
        return failures ? 1 : 77;
    }
    {
        cb_backend_info info;
        CHECK(cb_viewer_get_backend_info(viewer, &info) == CB_OK, "backend info");
        printf("renderer %s, headless %d, supported %d\n", info.renderer, info.headless, info.supported);
        CHECK(info.headless && info.supported, "headless and supported");
    }

    /* Entities, vector data, analysis settings. */
    {
        cb_color red = {1, 0, 0, 1}, green = {0, 1, 0, 1};
        cb_lonlatheight line[2] = {{-122.397, 37.783, 0}, {-122.393, 37.787, 0}};
        cb_terrain_analysis terrain;
        cb_viewshed viewshed;
        CHECK(cb_entity_add_marker(viewer, "m1", line[0], "start", red, CB_HEIGHT_CLAMP) == CB_OK, "add marker");
        CHECK(cb_entity_add_polyline(viewer, "l1", line, 2, green, 3.0f, CB_HEIGHT_CLAMP) == CB_OK, "add polyline");
        CHECK(cb_entity_set_visible(viewer, "m1", 1) == CB_OK, "set visible");
        CHECK(cb_entity_remove(viewer, "nothing") == CB_NOT_FOUND, "remove unknown entity");
        CHECK(cb_vector_source_add(viewer, "gj", NULL,
                                   "{\"type\":\"Feature\",\"properties\":{\"title\":\"P\"},\"geometry\":{\"type\":\"Point\",\"coordinates\":[-122.395,37.79]}}",
                                   1, 1) == 1, "vector source");
        CHECK(cb_vector_source_add(viewer, "bad", NULL, "{ not json", 1, 0) < 0, "a bad vector source is an error");
        cb_terrain_analysis_init(&terrain);
        terrain.mode = CB_TERRAIN_SLOPE;
        terrain.contour_interval_m = 10.0;
        CHECK(cb_viewer_set_terrain_analysis(viewer, &terrain) == CB_OK, "terrain analysis");
        cb_viewshed_init(&viewshed);
        viewshed.enabled = 1;
        viewshed.observer.lon_deg = -122.399;
        viewshed.observer.lat_deg = 37.791;
        viewshed.observer.height_m = 10;
        viewshed.max_distance_m = 1500;
        CHECK(cb_viewer_set_viewshed(viewer, &viewshed) == CB_OK, "viewshed");
    }

    {
        cb_camera_view view;
        CHECK(cb_viewer_get_camera_view(viewer, &view) == CB_OK, "camera view");
        view.distance_m = 1700.0;
        CHECK(cb_viewer_set_camera_view(viewer, &view) == CB_OK, "set camera view");
    }

    {
        int frame;
        for (frame = 0; frame < 400; ++frame) {
            CHECK(cb_viewer_render_frame(viewer) == 1, "render frame");
            if (failures) break;
        }
    }

    /* Analysis against the loaded tiles. */
    {
        double height = 0.0, above = 0.0, length = 0.0, area3d = 0.0;
        cb_lonlatheight centre = {-122.395, 37.790, 0.0};
        cb_lonlatheight path[2] = {{-122.397, 37.790, 0}, {-122.393, 37.790, 0}};
        cb_lonlatheight square[4] = {{-122.396, 37.789, 0}, {-122.394, 37.789, 0}, {-122.394, 37.791, 0}, {-122.396, 37.791, 0}};
        cb_result r = cb_surface_height(viewer, centre.lon_deg, centre.lat_deg, &height);
        CHECK(r == CB_OK && height > 5.0 && height < 150.0, "surface height near the centre of the tileset");
        centre.height_m = height + 25.0;
        CHECK(cb_height_above_terrain(viewer, centre, &above) == CB_OK && fabs(above - 25.0) < 0.01, "height above terrain");
        CHECK(cb_surface_height(viewer, 10.0, 10.0, &height) == CB_NOT_FOUND, "no surface far from the tileset");
        CHECK(cb_measure_polyline_clamped(viewer, path, 2, 20.0, &length) == CB_OK, "clamped polyline");
        {
            cb_distance flat;
            cb_measure_distance(path[0], path[1], &flat);
            CHECK(length >= flat.straight_m - 0.5 && length < flat.straight_m * 1.2, "a draped path is not shorter than the straight one");
        }
        CHECK(cb_measure_polygon_area_3d(viewer, square, 4, &area3d) == CB_OK && area3d > 0.0, "3D polygon area");
        {
            cb_los_result los;
            cb_lonlatheight high = {-122.395, 37.790, 800.0}, low = {-122.393, 37.788, 200.0};
            cb_lonlatheight underground;
            CHECK(cb_line_of_sight(viewer, high, low, "los-up", &los) == CB_OK && los.visible, "a high observer sees the ground");
            underground.lon_deg = -122.395;
            underground.lat_deg = 37.790;
            underground.height_m = -40.0;
            CHECK(cb_line_of_sight(viewer, underground, high, "los-down", &los) == CB_OK, "line of sight from underground");
            printf("underground: visible %d, %.2f of %.2f m\n", los.visible, los.visible_m, los.total_m);
            CHECK(!los.visible && los.visible_m < 100.0, "an observer under the surface is blocked by it");
        }
    }

    CHECK(cb_viewer_capture_frame(viewer, png) == CB_OK, "capture");
    {
        int frame;
        for (frame = 0; frame < 4; ++frame) cb_viewer_render_frame(viewer);
    }
    {
        FILE* f = fopen(png, "rb");
        unsigned char magic[8] = {0};
        CHECK(f != NULL, "screenshot file exists");
        if (f) {
            CHECK(fread(magic, 1, 8, f) == 8 && memcmp(magic, "\x89PNG\r\n\x1a\n", 8) == 0, "screenshot is a PNG");
            fclose(f);
        }
    }

    cb_viewer_shutdown(viewer);
    CHECK(!cb_viewer_is_initialized(viewer), "shut down");
    cb_viewer_destroy(viewer);
    cb_config_destroy(config);
    printf(failures ? "c_api: FAILED\n" : "c_api: ok\n");
    return failures ? 1 : 0;
}
