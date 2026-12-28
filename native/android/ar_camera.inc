// ar_camera.inc: part of ar.c. The camera's exposure and sensitivity in each frame (ARCore's
// image metadata), the torch, and why the last start failed. These ARCore functions are newer
// than the rest, so each is looked up on its own: an older ARCore runs without them.

static Snapshot *lentSnapshot(void);
static int configure(void);

typedef struct ArImageMetadata_ ArImageMetadata;
typedef struct {
    uint32_t tag;
    uint8_t type;
    uint32_t count;
    union {
        const uint8_t *u8;
        const int32_t *i32;
        const float *f;
        const int64_t *i64;
        const double *d;
        const void *r;
    } data;
} ArImageMetadataConstEntry;

// Camera2's tags (ACAMERA_SENSOR_START + 0 and + 2) and ARCore's torch mode
#define ACAMERA_SENSOR_EXPOSURE_TIME_ 0x000E0000
#define ACAMERA_SENSOR_SENSITIVITY_ 0x000E0002
#define AR_FLASH_MODE_TORCH_ 2

static ArStatus (*p_ArFrame_acquireImageMetadata)(const ArSession *, const ArFrame *, ArImageMetadata **);
static ArStatus (*p_ArImageMetadata_getConstEntry)(const ArSession *, const ArImageMetadata *, uint32_t, ArImageMetadataConstEntry *);
static void (*p_ArImageMetadata_release)(ArImageMetadata *);
static void (*p_ArConfig_setFlashMode)(const ArSession *, ArConfig *, int32_t);
static void (*p_ArSession_getConfig)(ArSession *, ArConfig *);
static int camera_api = -1;
static int torch_on;

// The ArFailure of the last start that failed (0 none) and ARCore's status then.
static int failure;
static int failure_status;

static void loadCameraApi(void) {
    if (camera_api >= 0) return;
    camera_api = 0;
    void *lib = dlopen("libarcore_sdk_c.so", RTLD_NOW);
    if (!lib) return;
    p_ArFrame_acquireImageMetadata = dlsym(lib, "ArFrame_acquireImageMetadata");
    p_ArImageMetadata_getConstEntry = dlsym(lib, "ArImageMetadata_getConstEntry");
    p_ArImageMetadata_release = dlsym(lib, "ArImageMetadata_release");
    p_ArConfig_setFlashMode = dlsym(lib, "ArConfig_setFlashMode");
    p_ArSession_getConfig = dlsym(lib, "ArSession_getConfig");
    camera_api = 1;
}

// The frame's exposure (seconds) and ISO into the snapshot; 0 for what the camera did not say.
static void readSensor(Snapshot *s) {
    s->exposure = 0;
    s->iso = 0;
    loadCameraApi();
    if (!p_ArFrame_acquireImageMetadata || !p_ArImageMetadata_getConstEntry || !p_ArImageMetadata_release) return;
    ArImageMetadata *meta = NULL;
    if (p_ArFrame_acquireImageMetadata(session, frame, &meta) != AR_SUCCESS_ || !meta) return;
    ArImageMetadataConstEntry e;
    memset(&e, 0, sizeof(e));
    if (p_ArImageMetadata_getConstEntry(session, meta, ACAMERA_SENSOR_EXPOSURE_TIME_, &e) == AR_SUCCESS_ && e.count > 0 && e.data.i64)
        s->exposure = (double)e.data.i64[0] * 1e-9;
    memset(&e, 0, sizeof(e));
    if (p_ArImageMetadata_getConstEntry(session, meta, ACAMERA_SENSOR_SENSITIVITY_, &e) == AR_SUCCESS_ && e.count > 0 && e.data.i32)
        s->iso = (double)e.data.i32[0];
    p_ArImageMetadata_release(meta);
}

// The torch in the session's configuration (configure calls it).
static void applyTorch(ArConfig *config) {
    loadCameraApi();
    if (p_ArConfig_setFlashMode) p_ArConfig_setFlashMode(session, config, torch_on ? AR_FLASH_MODE_TORCH_ : 0);
}

// The lent frame's exposure (seconds) and ISO; 0 when the frame has none.
int ar_native_camera(double *info) {
    Snapshot *s = lentSnapshot();
    info[0] = s ? s->exposure : 0;
    info[1] = s ? s->iso : 0;
    return s && (s->exposure > 0 || s->iso > 0);
}

// Turns the torch on or off; 1 when ARCore took it (or will, when the session starts), 0 when
// it has no torch mode or refused it (the device has no torch).
int ar_native_torch(int on) {
    loadCameraApi();
    torch_on = on != 0;
    if (!p_ArConfig_setFlashMode || !p_ArSession_getConfig) return 0;
    pthread_mutex_lock(&session_lock);
    int ok = 1;
    if (session) {
        // only the flash changes: making the configuration again would build the image targets'
        // database, tens of milliseconds an image
        ArConfig *config = NULL;
        p_ArConfig_create(session, &config);
        p_ArSession_getConfig(session, config);
        applyTorch(config);
        ok = p_ArSession_configure(session, config) == AR_SUCCESS_;
        p_ArConfig_destroy(config);
    }
    pthread_mutex_unlock(&session_lock);
    if (!ok) torch_on = 0;
    return ok;
}

// ARCore gives no control over the exposure: 0.
int ar_native_max_exposure(double seconds) {
    (void)seconds;
    return 0;
}

// ARCore has no high-resolution still while it runs: ar_capture_still is false.
int ar_native_still(const char *path) {
    (void)path;
    return 0;
}

int ar_native_still_poll(double *info) {
    (void)info;
    return 0;
}

// Why the last start failed (ArFailure), with ARCore's status as the message.
int ar_native_failure(char *message, int capacity) {
    if (message && capacity > 0) {
        if (failure) snprintf(message, (size_t)capacity, "ARCore status %d", failure_status);
        else message[0] = 0;
    }
    return failure;
}

// The ArFailure for ARCore's status when installing or creating the session failed.
static void failed(ArStatus result) {
    failure_status = (int)result;
    switch ((int)result) {
    case -100: failure = 3; break;
    case AR_UNAVAILABLE_DEVICE_NOT_COMPATIBLE_: case -102: failure = 1; break;
    case -103: failure = 5; break;
    case -104: failure = 6; break;
    case AR_UNAVAILABLE_USER_DECLINED_INSTALLATION_: failure = 4; break;
    default: failure = 8; break;
    }
}
