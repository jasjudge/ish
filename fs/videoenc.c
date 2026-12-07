#include <stdlib.h>
#include <string.h>
#include <VideoToolbox/VideoToolbox.h>
#include "debug.h"
#include "kernel/errno.h"
#include "kernel/fs.h"
#include "kernel/task.h"
#include "fs/dev.h"
#include "fs/devices.h"
#include "fs/dyndev.h"
#include "fs/path.h"
#include "fs/poll.h"
#include "fs/videoenc.h"

// Stop accepting frames when this many are being encoded, or when this much
// encoded video is waiting to be read
#define MAX_PENDING_FRAMES 8
#define MAX_OUTPUT (8 << 20)
#define MAX_LINE 512
#define MAX_DIMENSION 8192

struct videoenc {
    // everything that's used by the encoder's callback is locked by fd->lock
    struct fd *fd;
    char *out;
    size_t out_start, out_end, out_capacity;
    int pending_frames;
    bool finished; // no more output is coming
    int error;

    // the rest is only used when writing, and locked by write_lock
    lock_t write_lock;
    enum { state_header, state_frame_header, state_frame, state_end } state;
    char line[MAX_LINE];
    size_t line_len;

    CMVideoCodecType codec;
    int bitrate;
    int width, height;
    int fps_num, fps_den;
    VTCompressionSessionRef session;
    int64_t frame_num;
    uint8_t *frame;
    size_t frame_len, frame_size;
};

static bool out_append(struct videoenc *enc, const void *data, size_t size) {
    if (enc->out_start == enc->out_end)
        enc->out_start = enc->out_end = 0;
    if (enc->out_end + size > enc->out_capacity) {
        size_t capacity = enc->out_capacity ? enc->out_capacity : 1 << 20;
        while (capacity < enc->out_end + size)
            capacity *= 2;
        char *out = realloc(enc->out, capacity);
        if (out == NULL)
            return false;
        enc->out = out;
        enc->out_capacity = capacity;
    }
    memcpy(enc->out + enc->out_end, data, size);
    enc->out_end += size;
    return true;
}

static const uint8_t start_code[] = {0, 0, 0, 1};

static OSStatus get_parameter_set(struct videoenc *enc, CMFormatDescriptionRef format, size_t i, const uint8_t **data, size_t *size, size_t *count) {
    if (enc->codec == kCMVideoCodecType_HEVC)
        return CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(format, i, data, size, count, NULL);
    return CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, i, data, size, count, NULL);
}

// Converts from a length before each NAL unit to a start code before each one
static bool out_append_sample(struct videoenc *enc, CMSampleBufferRef sample) {
    bool keyframe = true;
    CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sample, false);
    if (attachments != NULL && CFArrayGetCount(attachments) > 0)
        keyframe = !CFDictionaryContainsKey(CFArrayGetValueAtIndex(attachments, 0), kCMSampleAttachmentKey_NotSync);
    if (keyframe) {
        CMFormatDescriptionRef format = CMSampleBufferGetFormatDescription(sample);
        size_t count = 1;
        for (size_t i = 0; i < count; i++) {
            const uint8_t *data;
            size_t size;
            if (get_parameter_set(enc, format, i, &data, &size, &count) != noErr)
                return false;
            if (!out_append(enc, start_code, sizeof(start_code)) || !out_append(enc, data, size))
                return false;
        }
    }

    CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
    size_t size = CMBlockBufferGetDataLength(block);
    size_t start = enc->out_start == enc->out_end ? 0 : enc->out_end;
    char *data;
    size_t contiguous;
    // almost always contiguous, but that isn't guaranteed
    CMBlockBufferRef copy = NULL;
    if (!CMBlockBufferIsRangeContiguous(block, 0, size)) {
        if (CMBlockBufferCreateContiguous(NULL, block, NULL, NULL, 0, size, 0, &copy) != noErr)
            return false;
        block = copy;
    }
    bool ok = CMBlockBufferGetDataPointer(block, 0, &contiguous, NULL, &data) == noErr &&
        out_append(enc, data, size);
    if (copy != NULL)
        CFRelease(copy);
    if (!ok)
        return false;

    // the length is 4 bytes, and so is a start code
    for (size_t off = 0; off + 4 <= size;) {
        uint32_t nal_size;
        memcpy(&nal_size, enc->out + start + off, sizeof(nal_size));
        memcpy(enc->out + start + off, start_code, sizeof(start_code));
        off += 4 + (size_t) ntohl(nal_size);
    }
    return true;
}

static void videoenc_callback(void *data, void *UNUSED(frame_data), OSStatus status, VTEncodeInfoFlags UNUSED(flags), CMSampleBufferRef sample) {
    struct videoenc *enc = data;
    struct fd *fd = enc->fd;
    lock(&fd->lock);
    enc->pending_frames--;
    if (status != noErr) {
        printk("video encoder: encoding failed: %d\n", (int) status);
        enc->error = _EIO;
    } else if (sample != NULL && !out_append_sample(enc, sample)) {
        enc->error = _ENOMEM;
    }
    notify(&fd->cond);
    unlock(&fd->lock);
    poll_wakeup(fd, POLL_READ | POLL_WRITE);
}

static int videoenc_open(int UNUSED(major), int UNUSED(minor), struct fd *fd) {
    struct videoenc *enc = calloc(1, sizeof(*enc));
    if (enc == NULL)
        return _ENOMEM;
    enc->fd = fd;
    enc->codec = kCMVideoCodecType_H264;
    lock_init(&enc->write_lock);
    fd->data = enc;
    return 0;
}

static int videoenc_close(struct fd *fd) {
    struct videoenc *enc = fd->data;
    if (enc->session != NULL) {
        // no callbacks after this
        VTCompressionSessionCompleteFrames(enc->session, kCMTimeInvalid);
        VTCompressionSessionInvalidate(enc->session);
        CFRelease(enc->session);
    }
    free(enc->frame);
    free(enc->out);
    free(enc);
    return 0;
}

static void set_int(VTCompressionSessionRef session, CFStringRef key, int value) {
    CFNumberRef number = CFNumberCreate(NULL, kCFNumberIntType, &value);
    VTSessionSetProperty(session, key, number);
    CFRelease(number);
}

static int start_session(struct videoenc *enc) {
    int format = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    CFNumberRef format_num = CFNumberCreate(NULL, kCFNumberIntType, &format);
    CFDictionaryRef surface = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const void *keys[] = {kCVPixelBufferPixelFormatTypeKey, kCVPixelBufferIOSurfacePropertiesKey};
    const void *values[] = {format_num, surface};
    CFDictionaryRef attrs = CFDictionaryCreate(NULL, keys, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    OSStatus status = VTCompressionSessionCreate(NULL, enc->width, enc->height, enc->codec, NULL, attrs, NULL, videoenc_callback, enc, &enc->session);
    CFRelease(attrs);
    CFRelease(surface);
    CFRelease(format_num);
    if (status != noErr) {
        printk("video encoder: couldn't create a session: %d\n", (int) status);
        enc->session = NULL;
        return _EIO;
    }

    double fps = (double) enc->fps_num / enc->fps_den;
    // about what people recommend for H.264, e.g. 5 Mbps for 1080p30
    if (enc->bitrate == 0)
        enc->bitrate = enc->width * (double) enc->height * fps * 0.08 + 100000;
    set_int(enc->session, kVTCompressionPropertyKey_AverageBitRate, enc->bitrate);
    set_int(enc->session, kVTCompressionPropertyKey_ExpectedFrameRate, fps + 0.5);
    set_int(enc->session, kVTCompressionPropertyKey_MaxKeyFrameInterval, fps * 5 + 1);
    // The output doesn't have timestamps, so frames need to come out in order
    VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
    VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_RealTime, kCFBooleanFalse);
    VTCompressionSessionPrepareToEncodeFrames(enc->session);
    return 0;
}

// a line before the frames, either options or the YUV4MPEG2 header
static int parse_header(struct videoenc *enc) {
    bool is_y4m = false;
    char *save;
    char *word = strtok_r(enc->line, " ", &save);
    if (word != NULL && strcmp(word, "YUV4MPEG2") == 0) {
        is_y4m = true;
        enc->fps_num = 25;
        enc->fps_den = 1;
        word = strtok_r(NULL, " ", &save);
    }
    for (; word != NULL; word = strtok_r(NULL, " ", &save)) {
        if (!is_y4m) {
            if (strcmp(word, "codec=h264") == 0)
                enc->codec = kCMVideoCodecType_H264;
            else if (strcmp(word, "codec=hevc") == 0)
                enc->codec = kCMVideoCodecType_HEVC;
            else if (strncmp(word, "bitrate=", 8) == 0 && atoi(word + 8) > 0)
                enc->bitrate = atoi(word + 8);
            else
                return _EINVAL;
            continue;
        }
        switch (word[0]) {
            case 'W': enc->width = atoi(word + 1); break;
            case 'H': enc->height = atoi(word + 1); break;
            case 'F':
                if (sscanf(word + 1, "%d:%d", &enc->fps_num, &enc->fps_den) != 2 || enc->fps_num <= 0 || enc->fps_den <= 0)
                    return _EINVAL;
                break;
            case 'C':
                // 420jpeg, 420mpeg2, and 420paldv only differ in where the color samples are
                if (strncmp(word, "C420", 4) != 0 || strncmp(word, "C420p", 5) == 0)
                    if (strcmp(word, "C420paldv") != 0)
                        return _EINVAL;
                break;
        }
    }
    if (!is_y4m)
        return 0;

    if (enc->width < 2 || enc->height < 2 || enc->width > MAX_DIMENSION || enc->height > MAX_DIMENSION ||
            enc->width % 2 != 0 || enc->height % 2 != 0)
        return _EINVAL;
    enc->frame_size = (size_t) enc->width * enc->height * 3 / 2;
    enc->frame = malloc(enc->frame_size);
    if (enc->frame == NULL)
        return _ENOMEM;
    enc->state = state_frame_header;
    return start_session(enc);
}

static void copy_frame(struct videoenc *enc, CVPixelBufferRef buffer) {
    size_t w = enc->width, h = enc->height;
    uint8_t *y = CVPixelBufferGetBaseAddressOfPlane(buffer, 0);
    size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(buffer, 0);
    for (size_t row = 0; row < h; row++)
        memcpy(y + row * y_stride, enc->frame + row * w, w);

    // the encoder wants the two color planes to be interleaved
    const uint8_t *u = enc->frame + w * h;
    const uint8_t *v = u + (w / 2) * (h / 2);
    uint8_t *uv = CVPixelBufferGetBaseAddressOfPlane(buffer, 1);
    size_t uv_stride = CVPixelBufferGetBytesPerRowOfPlane(buffer, 1);
    for (size_t row = 0; row < h / 2; row++) {
        uint8_t *restrict dst = uv + row * uv_stride;
        const uint8_t *restrict src_u = u + row * (w / 2);
        const uint8_t *restrict src_v = v + row * (w / 2);
        for (size_t x = 0; x < w / 2; x++) {
            dst[x * 2] = src_u[x];
            dst[x * 2 + 1] = src_v[x];
        }
    }
}

static int wait_for_room(struct videoenc *enc) {
    struct fd *fd = enc->fd;
    int err = 0;
    lock(&fd->lock);
    while (enc->error == 0 && (enc->pending_frames >= MAX_PENDING_FRAMES || enc->out_end - enc->out_start >= MAX_OUTPUT)) {
        if (fd->flags & O_NONBLOCK_) {
            err = _EAGAIN;
            break;
        }
        err = wait_for(&fd->cond, &fd->lock, NULL);
        if (err < 0)
            break;
    }
    if (enc->error != 0)
        err = enc->error;
    unlock(&fd->lock);
    return err;
}

static int encode_frame(struct videoenc *enc) {
    CVPixelBufferRef buffer;
    CVPixelBufferPoolRef pool = VTCompressionSessionGetPixelBufferPool(enc->session);
    if (pool == NULL || CVPixelBufferPoolCreatePixelBuffer(NULL, pool, &buffer) != kCVReturnSuccess) {
        // this happens when the app goes into the background
        printk("video encoder: couldn't get a buffer\n");
        return _EIO;
    }
    CVPixelBufferLockBaseAddress(buffer, 0);
    copy_frame(enc, buffer);
    CVPixelBufferUnlockBaseAddress(buffer, 0);

    lock(&enc->fd->lock);
    enc->pending_frames++;
    unlock(&enc->fd->lock);
    CMTime time = CMTimeMake(enc->frame_num++ * enc->fps_den, enc->fps_num);
    CMTime duration = CMTimeMake(enc->fps_den, enc->fps_num);
    OSStatus status = VTCompressionSessionEncodeFrame(enc->session, buffer, time, duration, NULL, NULL, NULL);
    CVPixelBufferRelease(buffer);
    if (status != noErr) {
        printk("video encoder: couldn't encode a frame: %d\n", (int) status);
        // there won't be a callback for this one
        lock(&enc->fd->lock);
        enc->pending_frames--;
        unlock(&enc->fd->lock);
        return _EIO;
    }
    return 0;
}

static void finish(struct videoenc *enc, int error) {
    if (enc->session != NULL)
        VTCompressionSessionCompleteFrames(enc->session, kCMTimeInvalid);
    struct fd *fd = enc->fd;
    lock(&fd->lock);
    if (enc->error == 0)
        enc->error = error;
    enc->finished = true;
    notify(&fd->cond);
    unlock(&fd->lock);
    poll_wakeup(fd, POLL_READ);
    enc->state = state_end;
}

static ssize_t videoenc_write(struct fd *fd, const void *buf, size_t size) {
    struct videoenc *enc = fd->data;
    const char *data = buf;
    size_t written = 0;
    int err = 0;

    lock(&enc->write_lock);
    while (written < size) {
        if (enc->state == state_end) {
            err = enc->error != 0 ? enc->error : _EPIPE;
            break;
        }

        if (enc->state == state_frame) {
            // Wait before taking the last piece, so there's always somewhere
            // for the frame to go, and this can be restarted after a signal
            size_t n = enc->frame_size - enc->frame_len;
            if (n > size - written)
                n = size - written;
            else if ((err = wait_for_room(enc)) < 0)
                break;
            memcpy(enc->frame + enc->frame_len, data + written, n);
            enc->frame_len += n;
            written += n;
            if (enc->frame_len == enc->frame_size) {
                enc->state = state_frame_header;
                if ((err = encode_frame(enc)) < 0)
                    break;
            }
            continue;
        }

        // everything else is a line
        char c = data[written++];
        if (c != '\n') {
            if (enc->line_len >= sizeof(enc->line) - 1) {
                err = _EINVAL;
                break;
            }
            enc->line[enc->line_len++] = c;
            continue;
        }
        enc->line[enc->line_len] = '\0';
        enc->line_len = 0;
        if (strcmp(enc->line, "END") == 0) {
            finish(enc, 0);
        } else if (enc->state == state_header) {
            if ((err = parse_header(enc)) < 0)
                break;
        } else if (strcmp(enc->line, "FRAME") == 0 || strncmp(enc->line, "FRAME ", 6) == 0) {
            enc->state = state_frame;
            enc->frame_len = 0;
        } else {
            err = _EINVAL;
            break;
        }
    }

    // anything else can't be recovered from
    if (err < 0 && err != _EINTR && err != _EAGAIN && enc->state != state_end)
        finish(enc, err);
    unlock(&enc->write_lock);
    if (err < 0 && (written == 0 || (err != _EINTR && err != _EAGAIN)))
        return err;
    return written;
}

static ssize_t videoenc_read(struct fd *fd, void *buf, size_t size) {
    struct videoenc *enc = fd->data;
    if (size == 0)
        return 0;
    ssize_t res = 0;
    lock(&fd->lock);
    while (enc->out_start == enc->out_end && !enc->finished && enc->error == 0) {
        if (fd->flags & O_NONBLOCK_) {
            res = _EAGAIN;
            goto out;
        }
        res = wait_for(&fd->cond, &fd->lock, NULL);
        if (res < 0)
            goto out;
    }
    size_t n = enc->out_end - enc->out_start;
    if (n == 0) {
        res = enc->error;
        goto out;
    }
    if (n > size)
        n = size;
    memcpy(buf, enc->out + enc->out_start, n);
    enc->out_start += n;
    res = n;
    notify(&fd->cond);
out:
    unlock(&fd->lock);
    if (res > 0)
        poll_wakeup(fd, POLL_WRITE);
    return res;
}

static int videoenc_poll(struct fd *fd) {
    struct videoenc *enc = fd->data;
    int types = 0;
    lock(&fd->lock);
    if (enc->out_start != enc->out_end || enc->finished || enc->error != 0)
        types |= POLL_READ;
    if (enc->error != 0 || (enc->pending_frames < MAX_PENDING_FRAMES && enc->out_end - enc->out_start < MAX_OUTPUT))
        types |= POLL_WRITE;
    unlock(&fd->lock);
    return types;
}

static struct dev_ops videoenc_dev = {
    .open = videoenc_open,
    .fd.read = videoenc_read,
    .fd.write = videoenc_write,
    .fd.poll = videoenc_poll,
    .fd.close = videoenc_close,
};

static const char hwencode_script[] =
"#!/bin/sh\n"
"# Created by iSH, and replaced every time it starts. Make a copy if you want to change it.\n"
"usage() {\n"
"    echo \"usage: hwencode [-c h264|hevc] [-b kilobits per second] [-s WIDTHxHEIGHT] input output\" >&2\n"
"    echo \"Encodes a video with the hardware encoder. The sound is copied as is.\" >&2\n"
"    exit 1\n"
"}\n"
"codec=h264 options= size=\n"
"while getopts c:b:s: opt; do\n"
"    case $opt in\n"
"        c) codec=$OPTARG ;;\n"
"        b) options=\" bitrate=${OPTARG}000\" ;;\n"
"        s) size=$OPTARG ;;\n"
"        *) usage ;;\n"
"    esac\n"
"done\n"
"shift $((OPTIND - 1))\n"
"[ $# = 2 ] || usage\n"
"case $codec in h264|hevc) ;; *) usage ;; esac\n"
"command -v ffmpeg >/dev/null || { echo \"hwencode needs ffmpeg, install it with: apk add ffmpeg\" >&2; exit 1; }\n"
"fps=$(ffprobe -v error -select_streams v:0 -show_entries stream=r_frame_rate -of csv=p=0 \"$1\" | head -n 1 | tr -d ,)\n"
"[ -n \"$fps\" ] || { echo \"hwencode: no video in $1\" >&2; exit 1; }\n"
"# the encoder needs an even width and height\n"
"scale='crop=trunc(iw/2)*2:trunc(ih/2)*2'\n"
"[ -n \"$size\" ] && scale=scale=$(echo \"$size\" | tr x :)\n"
"tag=; [ $codec = hevc ] && tag='-tag:v hvc1'\n"
"exec 3<>/dev/video-encoder || exit 1\n"
"echo \"codec=$codec$options\" >&3\n"
"{\n"
"    ffmpeg -nostdin -v error -i \"$1\" -map 0:v:0 -r \"$fps\" -vf \"$scale\" -pix_fmt yuv420p -f yuv4mpegpipe -blocksize 1048576 pipe:3 &\n"
"    ffmpeg=$!\n"
"    trap 'kill -9 $ffmpeg; exit 1' TERM\n"
"    wait $ffmpeg\n"
"    res=$?\n"
"    echo END >&3\n"
"    exit $res\n"
"} &\n"
"# there are no timestamps in what comes out of the encoder, so make some\n"
"ffmpeg -nostdin -v error -y -framerate \"$fps\" -f $codec -i pipe:0 -i \"$1\" -map 0:v -map '1:a?' -c copy -bsf:v \"setts=ts=N/($fps)/TB_OUT:duration=1/($fps)/TB_OUT\" $tag \"$2\" <&3\n"
"res=$?\n"
"exec 3>&-\n"
"# if this half failed, nothing is reading from the encoder, so the other half is stuck\n"
"[ $res = 0 ] || kill $! 2>/dev/null\n"
"wait $! || res=1\n"
"exit $res\n";

int videoenc_init(void) {
    int err = dyn_dev_register(&videoenc_dev, DEV_CHAR, DYN_DEV_MAJOR, DEV_VIDEO_ENCODER_MINOR);
    if (err < 0)
        return err;
    generic_mknodat(AT_PWD, "/dev/video-encoder", S_IFCHR|0666, dev_make(DYN_DEV_MAJOR, DEV_VIDEO_ENCODER_MINOR));

    // it's fine if this doesn't work, e.g. if /usr/local/bin doesn't exist
    struct fd *fd = generic_open("/usr/local/bin/hwencode", O_WRONLY_ | O_CREAT_ | O_TRUNC_, 0755);
    if (!IS_ERR(fd)) {
        fd->ops->write(fd, hwencode_script, sizeof(hwencode_script) - 1);
        fd_close(fd);
    }
    return 0;
}
