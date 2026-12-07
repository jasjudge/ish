#ifndef FS_VIDEOENC_H
#define FS_VIDEOENC_H

// Creates /dev/video-encoder, which encodes video using the hardware encoder,
// and the hwencode script, which makes it easy to use with ffmpeg. Only available
// on Apple platforms. Must be called with a valid current.
//
// To use the device, open it for reading and writing. Every open file is a
// separate encoder. Write:
// - optionally, a line of options separated by spaces:
//     codec=h264 or codec=hevc
//     bitrate=<bits per second>
// - a stream in YUV4MPEG2 format, with 8-bit 4:2:0 color
// - "END\n"
// and read an H.264 or HEVC elementary stream (Annex B), until the end of the
// file. There's only room for so much encoded video, so reading and writing have
// to happen at the same time.
int videoenc_init(void);

#endif
