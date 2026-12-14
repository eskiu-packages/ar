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

// Turns the torch on or off; 1 when the camera can be configured (iOS 16 and later).
int ar_native_torch(int on) {
    torchOn = on != 0;
    if (@available(iOS 16.0, *)) {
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

// Why the last start failed (ArFailure), with the platform's description.
int ar_native_failure(char *message, int capacity) {
    if (message && capacity > 0) snprintf(message, (size_t)capacity, "%s", failureMessage);
    return failure;
}
