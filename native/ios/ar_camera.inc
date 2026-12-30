// ar_camera.inc: part of ar.m. The camera's exposure and ISO in each frame, the torch and a cap
// on the exposure (the session's capture device, iOS 16 and later), and why the last start
// failed.

static bool torchOn;
static double maxExposure;

// The capture device the running configuration lets an app configure, or nil.
static AVCaptureDevice *captureDevice(void) API_AVAILABLE(ios(16.0)) {
    ARConfiguration *c = session.configuration;
    if ([c isKindOfClass:ARWorldTrackingConfiguration.class]) return ARWorldTrackingConfiguration.configurableCaptureDeviceForPrimaryCamera;
    if ([c isKindOfClass:ARFaceTrackingConfiguration.class]) return ARFaceTrackingConfiguration.configurableCaptureDeviceForPrimaryCamera;
    if ([c isKindOfClass:ARBodyTrackingConfiguration.class]) return ARBodyTrackingConfiguration.configurableCaptureDeviceForPrimaryCamera;
    return nil;
}

// The torch and the exposure cap on the session's capture device (again after each run).
static void applyCameraControls(void) {
    if (@available(iOS 16.0, *)) {
        AVCaptureDevice *d = captureDevice();
        if (!d || ![d lockForConfiguration:nil]) return;
        if (d.hasTorch) {
            AVCaptureTorchMode mode = torchOn ? AVCaptureTorchModeOn : AVCaptureTorchModeOff;
            if (d.torchMode != mode && [d isTorchModeSupported:mode]) d.torchMode = mode;
        }
        if (maxExposure > 0) {
            CMTime lo = d.activeFormat.minExposureDuration, hi = d.activeFormat.maxExposureDuration;
            double s = maxExposure;
            if (CMTIME_IS_VALID(lo) && s < CMTimeGetSeconds(lo)) s = CMTimeGetSeconds(lo);
            if (CMTIME_IS_VALID(hi) && s > CMTimeGetSeconds(hi)) s = CMTimeGetSeconds(hi);
            d.activeMaxExposureDuration = CMTimeMakeWithSeconds(s, 1000000000);
        } else {
            d.activeMaxExposureDuration = kCMTimeInvalid;
        }
        [d unlockForConfiguration];
    }
}

// The lent frame's exposure (seconds) and ISO (iOS 16 and later); 0 for what is not known.
int ar_native_camera(double *info) {
    info[0] = 0;
    info[1] = 0;
    if (!lent) return 0;
    info[0] = lent.camera.exposureDuration;
    if (@available(iOS 16.0, *)) {
        AVCaptureDevice *d = captureDevice();
        if (d) info[1] = d.ISO;
    }
    return info[0] > 0 || info[1] > 0;
}

// Turns the torch on or off; 1 when the camera can be configured (iOS 16 and later) and has a
// torch that can be used now (a hot phone's cannot).
int ar_native_torch(int on) {
    torchOn = false;
    if (@available(iOS 16.0, *)) {
        AVCaptureDevice *d = running ? captureDevice() : [ARWorldTrackingConfiguration configurableCaptureDeviceForPrimaryCamera];
        if (on && (!d.hasTorch || !d.torchAvailable)) return 0;
        torchOn = on != 0;
        if (running) applyCameraControls();
        return 1;
    }
    return 0;
}

// Caps the sensor's exposure at seconds (0 or less: the camera's own); 1 when it can.
int ar_native_max_exposure(double seconds) {
    maxExposure = seconds > 0 ? seconds : 0;
    if (@available(iOS 16.0, *)) {
        if (running) applyCameraControls();
        return 1;
    }
    return 0;
}

// High-resolution stills (captureHighResolutionFrame, iOS 16 and later): one at a time, taken
// by ARKit and encoded on stillQueue, its result kept under stillLock for ar_native_still_poll
// (0 none, 1 written with its info, -1 failed).
static NSLock *stillLock;
static bool stillBusy;
static int stillState;
static double stillInfo[24];
static dispatch_queue_t stillQueue;

// A still's info, by value into the encoding block (blocks cannot capture arrays).
typedef struct { double v[24]; } StillInfo;

static void stillDone(int state, const double *info) {
    [stillLock lock];
    stillState = state;
    if (info) memcpy(stillInfo, info, sizeof stillInfo);
    stillBusy = false;
    [stillLock unlock];
}

int ar_native_still(const char *path) {
    if (@available(iOS 16.0, *)) {
        if (!path || !running || !session) return 0;
        static dispatch_once_t once;
        dispatch_once(&once, ^{
            stillLock = [NSLock new];
            stillQueue = dispatch_queue_create("eskiu.ar.stills", DISPATCH_QUEUE_SERIAL);
        });
        [stillLock lock];
        bool busy = stillBusy;
        if (!busy) {
            stillBusy = true;
            stillState = 0;
        }
        [stillLock unlock];
        if (busy) return 0;
        NSString *file = [NSString stringWithUTF8String:path];
        [session captureHighResolutionFrameWithCompletion:^(ARFrame *frame, NSError *error) {
            if (!frame || !frame.capturedImage) {
                stillDone(-1, NULL);
                return;
            }
            StillInfo info = {{0}};
            info.v[0] = frame.timestamp * 1e9;
            ARCamera *cam = frame.camera;
            putMatrix(&info.v[2], cam.transform);
            simd_float3x3 k = cam.intrinsics;
            info.v[18] = k.columns[0][0];
            info.v[19] = k.columns[1][1];
            info.v[20] = k.columns[2][0];
            info.v[21] = k.columns[2][1];
            info.v[22] = cam.imageResolution.width;
            info.v[23] = cam.imageResolution.height;
            CVPixelBufferRef pixels = CVPixelBufferRetain(frame.capturedImage);
            dispatch_async(stillQueue, ^{
                static CIContext *context;
                static dispatch_once_t ctxOnce;
                dispatch_once(&ctxOnce, ^{ context = [CIContext contextWithOptions:nil]; });
                CIImage *image = [CIImage imageWithCVPixelBuffer:pixels];
                CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
                NSData *jpeg = [context JPEGRepresentationOfImage:image colorSpace:srgb
                    options:@{(id)kCGImageDestinationLossyCompressionQuality: @0.92}];
                CGColorSpaceRelease(srgb);
                CVPixelBufferRelease(pixels);
                bool ok = jpeg && [jpeg writeToFile:file atomically:NO];
                stillDone(ok ? 1 : -1, ok ? info.v : NULL);
            });
        }];
        return 1;
    }
    return 0;
}

int ar_native_still_poll(double *info) {
    if (!stillLock) return 0;
    [stillLock lock];
    int state = stillState;
    stillState = 0;
    if (state == 1) memcpy(info, stillInfo, sizeof stillInfo);
    [stillLock unlock];
    return state;
}

// Why the last start failed (ArFailure), with the platform's description.
int ar_native_failure(char *message, int capacity) {
    if (message && capacity > 0) snprintf(message, (size_t)capacity, "%s", failureMessage);
    return failure;
}
