// ar_depth.inc: the frame's depth image, how sure ARCore is of it, and starting depth again when it stops. Part of ar.c, which #includes it (one translation unit).

// ARCore can hand out the last depth image from before for seconds after losing tracking; one
// is normally less than 0.1 s old.
#define MAX_DEPTH_AGE_NS 500000000

// The frame's depth, the intrinsics of the camera texture it covers (the CPU image may have
// another shape), and how sure ARCore is of it.
static void readDepth(Snapshot *s) {
    s->has_depth = 0;
    s->depth_sure_width = s->depth_sure_height = 0;
    ArImage *image = NULL;
    if (p_ArFrame_acquireDepthImage16Bits(session, frame, &image) != AR_SUCCESS_ || !image) return;
    int32_t w = 0, h = 0, row = 0, length = 0;
    int64_t taken = 0;
    const uint8_t *data = NULL;
    p_ArImage_getTimestamp(session, image, &taken);
    p_ArImage_getWidth(session, image, &w);
    p_ArImage_getHeight(session, image, &h);
    p_ArImage_getPlaneRowStride(session, image, 0, &row);
    p_ArImage_getPlaneData(session, image, 0, &data, &length);
    size_t need = (size_t)w * h * 2;
    if (last_timestamp - taken <= MAX_DEPTH_AGE_NS && w > 0 && h > 0 && data && row >= w * 2 && (int64_t)(h - 1) * row + w * 2 <= length) {
        s->depth = grow(s->depth, &s->depth_cap, need);
        if (s->depth_cap >= need) {
            for (int y = 0; y < h; y++) memcpy((uint8_t *)s->depth + (size_t)y * w * 2, data + (size_t)y * row, (size_t)w * 2);
            s->depth_width = w;
            s->depth_height = h;
            // an image of zeros has no depth
            for (size_t i = 0; i < (size_t)w * h && !s->has_depth; i++) s->has_depth = s->depth[i] != 0;
        }
    }
    p_ArImage_release(image);
    if (!s->has_depth) return;
    float fx = 0, fy = 0, cx = 0, cy = 0;
    int32_t tw = 0, th = 0;
    ArCamera *camera = NULL;
    ArCameraIntrinsics *k = NULL;
    p_ArFrame_acquireCamera(session, frame, &camera);
    p_ArCameraIntrinsics_create(session, &k);
    p_ArCamera_getTextureIntrinsics(session, camera, k);
    p_ArCameraIntrinsics_getFocalLength(session, k, &fx, &fy);
    p_ArCameraIntrinsics_getPrincipalPoint(session, k, &cx, &cy);
    p_ArCameraIntrinsics_getImageDimensions(session, k, &tw, &th);
    p_ArCameraIntrinsics_destroy(k);
    p_ArCamera_release(camera);
    double sx = tw > 0 ? (double)w / tw : 0, sy = th > 0 ? (double)h / th : 0;
    s->depth_camera[0] = fx * sx;
    s->depth_camera[1] = fy * sy;
    s->depth_camera[2] = cx * sx;
    s->depth_camera[3] = cy * sy;
    ArImage *sure = NULL;
    if (p_ArFrame_acquireRawDepthConfidenceImage(session, frame, &sure) != AR_SUCCESS_ || !sure) return;
    p_ArImage_getWidth(session, sure, &w);
    p_ArImage_getHeight(session, sure, &h);
    if (w > 0 && h > 0 && w <= 4096 && h <= 4096) {
        need = (size_t)w * h;
        s->depth_sure = grow(s->depth_sure, &s->depth_sure_cap, need);
        if (s->depth_sure_cap >= need && copyPlane8(sure, s->depth_sure, w, h)) {
            s->depth_sure_width = w;
            s->depth_sure_height = h;
        }
    }
    p_ArImage_release(sure);
}

// Tracking lost soon after depth began can leave ARCore tracking again with no depth for as
// long as the session runs. When the camera has moved for 4 s with tracking and without depth,
// depth is turned off for 1.5 s and on again, which leaves tracking alone; up to 4 times,
// waiting twice as long after each, until depth is back.
#define DEPTH_STALL_MOVED 0.25
#define DEPTH_STALL_STEP 0.03
#define DEPTH_STALL_NS 4000000000LL
#define DEPTH_OFF_NS 1500000000LL
#define DEPTH_RESTARTS 4

static int depth_wanted;
static struct { int lost, restarts, due; double at[3], moved; int64_t moved_at, on_at; } stall;

static void setDepth(int on) {
    ArConfig *config = NULL;
    p_ArConfig_create(session, &config);
    p_ArSession_getConfig(session, config);
    p_ArConfig_setDepthMode(session, config, on ? AR_DEPTH_MODE_AUTOMATIC_ : 0);
    p_ArSession_configure(session, config);
    p_ArConfig_destroy(config);
}

// Before the session's update: depth off or on again when it is time.
static void restartDepth(void) {
    if (stall.due) {
        stall.due = 0;
        setDepth(0);
        stall.on_at = last_timestamp + DEPTH_OFF_NS;
    } else if (stall.on_at && last_timestamp > stall.on_at) {
        stall.on_at = 0;
        setDepth(1);
    }
}

static void checkDepth(const Snapshot *s) {
    if (s->has_depth) stall.restarts = 0;
    if (s->has_depth || !depth_wanted || stall.on_at || stall.restarts >= DEPTH_RESTARTS || !p_ArSession_getConfig || s->camera[0] != 2) {
        stall.lost = 0;
        return;
    }
    const double *at = &s->camera[14];
    if (!stall.lost) {
        stall.lost = 1;
        memcpy(stall.at, at, sizeof(stall.at));
        stall.moved = 0;
        stall.moved_at = 0;
    }
    if (!stall.moved_at) {
        // along the path: small steps are a still hand's shake, large ones ARCore correcting itself
        double x = at[0] - stall.at[0], y = at[1] - stall.at[1], z = at[2] - stall.at[2], step = sqrt(x * x + y * y + z * z);
        if (step > DEPTH_STALL_STEP) {
            memcpy(stall.at, at, sizeof(stall.at));
            if (step < DEPTH_STALL_MOVED) stall.moved += step;
        }
        if (stall.moved > DEPTH_STALL_MOVED) stall.moved_at = last_timestamp;
    } else if (last_timestamp - stall.moved_at > DEPTH_STALL_NS << stall.restarts) {
        fprintf(stderr, "ar: ARCore tracks and gives no depth, starting it again\n");
        stall.due = 1;
        stall.restarts++;
        stall.lost = 0;
    }
}
