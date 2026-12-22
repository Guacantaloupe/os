/* Included only by the opt-in VirtIO GPU hotplug test build. */
static u32 gpu_test_hotplug_stage;
static u32 gpu_test_scanout;
static u32 gpu_test_width;
static u32 gpu_test_height;
static u64 gpu_test_next_tick;

static void gpu_test_hotplug_poll(void) {
    u64 now = gpu_ticks();
    if (!gpu_test_next_tick) {
        gpu_test_scanout = gpu.scanout_id;
        gpu_test_width = gpu.reported_width;
        gpu_test_height = gpu.reported_height;
        gpu_test_next_tick = now + 400U;
        return;
    }
    if (gpu_test_hotplug_stage >= 3U || now < gpu_test_next_tick) return;
    ++gpu_test_hotplug_stage;
    gpu_test_next_tick = now + 800U;
    gpu.display_refresh_pending = 1U;
}

static void gpu_test_hotplug_display(gpu_display_info_response_t *display) {
    if (!gpu_test_hotplug_stage || gpu_test_scanout >= GPU_MAX_SCANOUTS)
        return;
    for (u32 i = 0; i < GPU_MAX_SCANOUTS; ++i)
        display->scanouts[i].enabled = 0U;
    if (gpu_test_hotplug_stage == 1U) return;
    gpu_display_one_t *scanout = &display->scanouts[gpu_test_scanout];
    scanout->enabled = 1U;
    scanout->width = gpu_test_hotplug_stage == 2U ? 1024U : gpu_test_width;
    scanout->height = gpu_test_hotplug_stage == 2U ? 768U : gpu_test_height;
}
