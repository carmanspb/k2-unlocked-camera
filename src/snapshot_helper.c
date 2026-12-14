// SPDX-License-Identifier: GPL-3.0-only
// clang-format off
#include <stddef.h>
#include <stdio.h>
#include <jpeglib.h>
// clang-format on
#include <libavcodec/avcodec.h>
#include <libavutil/pixfmt.h>
#include <stdint.h>
#include <stdlib.h>
#define H264_MAX (2 * 1024 * 1024)
static uint8_t expand_sample(uint8_t sample, int offset, int range) {
  int value = ((int)sample - offset) * 255 + range / 2;
  if (value <= 0) return 0;
  value /= range;
  return value >= 255 ? 255 : (uint8_t)value;
}

static void expand_row(uint8_t* output, const uint8_t* input, int width, int stride, int offset,
                       int range) {
  for (int x = 0; x < width; x++) output[x] = expand_sample(input[x], offset, range);
  for (int x = width; x < stride; x++) output[x] = output[width - 1];
}

static int drain(AVCodecContext* dec, AVFrame* frame, AVFrame* newest, int* count) {
  for (;;) {
    int rc = avcodec_receive_frame(dec, frame);
    if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) return 0;
    if (rc < 0) return -1;
    av_frame_unref(newest);
    if (av_frame_ref(newest, frame) < 0) return -1;
    (*count)++;
    av_frame_unref(frame);
  }
}
static int submit(AVCodecContext* dec, AVFrame* frame, AVFrame* newest, uint8_t* data, int size,
                  int* count) {
  AVPacket* pkt = av_packet_alloc();
  if (!pkt) return -1;
  pkt->data = data;
  pkt->size = size;
  int rc = avcodec_send_packet(dec, pkt);
  av_packet_free(&pkt);
  return rc < 0 ? -1 : drain(dec, frame, newest, count);
}
int main(int argc, char** argv) {
  if (argc != 2) return 2;
  char* end = NULL;
  unsigned long expected = strtoul(argv[1], &end, 10);
  if (!*argv[1] || *end || !expected || expected > 600) return 2;
  uint8_t* bytes = calloc(H264_MAX + AV_INPUT_BUFFER_PADDING_SIZE, 1);
  if (!bytes) return 2;
  size_t length = 0;
  while (length < H264_MAX) {
    size_t n = fread(bytes + length, 1, H264_MAX - length, stdin);
    length += n;
    if (n == 0) break;
  }
  if (!length || ferror(stdin) || !feof(stdin)) return 2;
  const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_H264);
  AVCodecParserContext* parser = av_parser_init(AV_CODEC_ID_H264);
  AVCodecContext* dec = avcodec_alloc_context3(codec);
  AVFrame *frame = av_frame_alloc(), *newest = av_frame_alloc();
  if (!codec || !parser || !dec || !frame || !newest) return 2;
  dec->thread_count = 1;
  if (avcodec_open2(dec, codec, NULL) < 0) return 2;
  size_t offset = 0;
  int count = 0;
  while (offset < length) {
    uint8_t* packet_data = NULL;
    int packet_size = 0;
    int used = av_parser_parse2(parser, dec, &packet_data, &packet_size, bytes + offset,
                                (int)(length - offset), AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
    if (used <= 0) return 2;
    offset += (size_t)used;
    if (packet_size && submit(dec, frame, newest, packet_data, packet_size, &count)) return 2;
  }
  uint8_t* packet_data = NULL;
  int packet_size = 0;
  av_parser_parse2(parser, dec, &packet_data, &packet_size, NULL, 0, AV_NOPTS_VALUE, AV_NOPTS_VALUE,
                   0);
  if (packet_size && submit(dec, frame, newest, packet_data, packet_size, &count)) return 2;
  if (avcodec_send_packet(dec, NULL) < 0 || drain(dec, frame, newest, &count)) return 2;
  if ((unsigned long)count != expected ||
      (newest->format != AV_PIX_FMT_YUV420P && newest->format != AV_PIX_FMT_YUVJ420P)) {
    return 2;
  }
  struct jpeg_compress_struct jpeg;
  struct jpeg_error_mgr error;
  jpeg.err = jpeg_std_error(&error);
  jpeg_create_compress(&jpeg);
  unsigned char* result = NULL;
  unsigned long result_size = 0;
  jpeg_mem_dest(&jpeg, &result, &result_size);
  jpeg.image_width = newest->width;
  jpeg.image_height = newest->height;
  jpeg.input_components = 3;
  jpeg.in_color_space = JCS_YCbCr;
  jpeg_set_defaults(&jpeg);
  jpeg.raw_data_in = TRUE;
  jpeg_set_quality(&jpeg, 80, TRUE);
  int limited =
      newest->color_range == AVCOL_RANGE_MPEG ||
      (newest->color_range == AVCOL_RANGE_UNSPECIFIED && newest->format == AV_PIX_FMT_YUV420P);
  int chroma_width = (newest->width + 1) / 2;
  int ystride = (newest->width + 15) & ~15;
  int cstride = (chroma_width + 7) & ~7;
  size_t scratch_size = (size_t)ystride * 16 + (size_t)cstride * 16;
  uint8_t* scratch = limited ? malloc(scratch_size) : NULL;
  if (limited && !scratch) return 2;
  jpeg_start_compress(&jpeg, TRUE);
  while (jpeg.next_scanline < jpeg.image_height) {
    JSAMPROW yrows[16], urows[8], vrows[8];
    JSAMPARRAY planes[3] = {yrows, urows, vrows};
    for (int i = 0; i < 16; i++) {
      int row = (int)jpeg.next_scanline + i;
      if (row >= newest->height) row = newest->height - 1;
      yrows[i] = newest->data[0] + row * newest->linesize[0];
      if (limited) {
        uint8_t* output = scratch + (size_t)i * ystride;
        expand_row(output, yrows[i], newest->width, ystride, 16, 219);
        yrows[i] = output;
      }
    }
    for (int i = 0; i < 8; i++) {
      int row = (int)jpeg.next_scanline / 2 + i;
      if (row >= (newest->height + 1) / 2) row = (newest->height + 1) / 2 - 1;
      urows[i] = newest->data[1] + row * newest->linesize[1];
      vrows[i] = newest->data[2] + row * newest->linesize[2];
      if (limited) {
        uint8_t* u = scratch + (size_t)ystride * 16 + (size_t)i * cstride;
        uint8_t* v = scratch + (size_t)ystride * 16 + (size_t)cstride * 8 + (size_t)i * cstride;
        expand_row(u, urows[i], chroma_width, cstride, 16, 224);
        expand_row(v, vrows[i], chroma_width, cstride, 16, 224);
        urows[i] = u;
        vrows[i] = v;
      }
    }
    if (jpeg_write_raw_data(&jpeg, planes, 16) != 16) return 2;
  }
  jpeg_finish_compress(&jpeg);
  free(scratch);
  if (result_size < 4 || result_size > H264_MAX || result[0] != 0xff || result[1] != 0xd8 ||
      fwrite(result, 1, result_size, stdout) != result_size)
    return 2;
  free(result);
  jpeg_destroy_compress(&jpeg);
  av_frame_free(&newest);
  av_frame_free(&frame);
  avcodec_free_context(&dec);
  av_parser_close(parser);
  free(bytes);
  return 0;
}
