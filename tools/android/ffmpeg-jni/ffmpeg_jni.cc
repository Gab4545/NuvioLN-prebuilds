/*
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This modified decoder module is distributed with NuvioTV under GPL-3.0-only.
 * It is based on AndroidX Media3 decoder_ffmpeg; the original Apache-2.0 notice
 * is preserved below. Additional downmix behavior was adapted from Kodi
 * (GPL-2.0-or-later). See this module's NOTICE.md for provenance details.
 */
/*
 * Copyright (C) 2016 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
/*
 * Nuvio (Android .apk) changes, vendored from NuvioTV's ffmpeg-decoder-downmix:
 *  - output plan per track: PCM (16-bit or float, source channels up to 8),
 *    AC3 (5.1 at 640 kb/s, 2.0 at 192 kb/s) or E-AC3 (5.1 at 1024 kb/s);
 *  - DTS core-only decode when the output is lossy or narrower; full decode
 *    (XLL) with AV_EF_EXPLODE and a core-only reopen when an HD extension fails;
 *  - TrueHD/MLP: the decoder's own downmix to the target layout;
 *  - encoder at the source rate when 32/44.1/48 kHz, else 48 kHz; FIFO 8192;
 *  - donor tracks: resampling by a ratio (pitch follows) and silence for gaps
 *    between input timestamps, so the sink sees continuous audio.
 */
#include <android/log.h>
#include <jni.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

extern "C" {
#ifdef __cplusplus
#define __STDC_CONSTANT_MACROS
#ifdef _STDINT_H
#undef _STDINT_H
#endif
#include <stdint.h>
#endif
#include <libavcodec/avcodec.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/downmix_info.h>
#include <libavutil/error.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#define LOG_TAG "ffmpeg_jni"
#define LOGE(...) \
  ((void)__android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__))
#define LOGI(...) \
  ((void)__android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__))
#define LOGD(...) \
  ((void)__android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__))

#define LIBRARY_FUNC(RETURN_TYPE, NAME, ...)                               \
  extern "C" {                                                             \
  JNIEXPORT RETURN_TYPE                                                    \
  Java_androidx_media3_decoder_ffmpeg_FfmpegLibrary_##NAME(JNIEnv* env,    \
                                                           jobject thiz,   \
                                                           ##__VA_ARGS__); \
  }                                                                        \
  JNIEXPORT RETURN_TYPE                                                    \
  Java_androidx_media3_decoder_ffmpeg_FfmpegLibrary_##NAME(                \
      JNIEnv* env, jobject thiz, ##__VA_ARGS__)

#define AUDIO_DECODER_FUNC(RETURN_TYPE, NAME, ...)               \
  extern "C" {                                                   \
  JNIEXPORT RETURN_TYPE                                          \
  Java_androidx_media3_decoder_ffmpeg_FfmpegAudioDecoder_##NAME( \
      JNIEnv* env, jobject thiz, ##__VA_ARGS__);                 \
  }                                                              \
  JNIEXPORT RETURN_TYPE                                          \
  Java_androidx_media3_decoder_ffmpeg_FfmpegAudioDecoder_##NAME( \
      JNIEnv* env, jobject thiz, ##__VA_ARGS__)

#define ERROR_STRING_BUFFER_LENGTH 256

static const AVSampleFormat OUTPUT_FORMAT_PCM_16BIT = AV_SAMPLE_FMT_S16;
static const AVSampleFormat OUTPUT_FORMAT_PCM_FLOAT = AV_SAMPLE_FMT_FLT;
// Default center level when no downmix metadata is present (-3 dB).
static const double DEFAULT_CENTER_MIX_LEVEL = M_SQRT1_2;
// Kodi AudioEngine limiter defaults. The limiter sits after rematrixing and
// catches decoded/remixed float peaks without permanently lowering the mix.
static const float LIMITER_DEFAULT_SAMPLE_RATE = 48000.0f;
static const float LIMITER_HOLD_SECONDS = 0.025f;
static const float LIMITER_RELEASE_SECONDS = 0.1f;

// Same values as FfmpegAudioDecoder.java (android/app/src/main/java/androidx/media3/decoder/ffmpeg):
static const int AUDIO_DECODER_ERROR_INVALID_DATA = -1;
static const int AUDIO_DECODER_ERROR_OTHER = -2;
// Output codecs (FfmpegAudioDecoder.ENCODE_*).
static const int ENCODE_NONE = 0;
static const int ENCODE_AC3 = 1;
static const int ENCODE_EAC3 = 2;
// State bits (FfmpegAudioDecoder.STATE_*).
static const int STATE_CORE_FALLBACK = 1;

// Media3's C.TIME_UNSET.
static const int64_t TIME_UNSET = INT64_MIN + 1;
// Donor gaps: filled from 40 ms up to 30 min; each decode call writes at most
// this much silence (the output buffer of one input buffer stays bounded).
static const int64_t GAP_MIN_US = 40000;
static const int64_t GAP_MAX_US = 1800LL * 1000000LL;
static const int64_t SILENCE_CAP_PCM_US = 2000000;
static const int64_t SILENCE_CAP_ENCODED_US = 10000000;
// Tizen's converter (src/dts/dts_remux.c) sizes the encoder FIFO the same way.
static const int ENCODER_FIFO_FRAMES = 8192;

struct AudioLimiter {
  float attenuation;
  float sample_rate;
  int hold_counter;
  float increase;
};

struct DecoderContext {
  const AVCodec* codec;
  AVCodecContext* codec_context;
  SwrContext* resample_context;
  AVSampleFormat output_sample_format;
  AVChannelLayout input_layout;
  AVChannelLayout output_layout;
  jint requested_output_channel_count;
  char* requested_output_layout_name;
  double center_mix_level;
  // LFE share mixed into the other channels when the downmix layout has no LFE.
  double lfe_mix_level;
  bool downmix_normalization_enabled;
  bool has_input_layout;
  bool has_output_layout;
  bool has_center_mix_level;
  bool downmix_active;
  AudioLimiter limiter;
  int resampler_in_rate;

  // Output plan.
  int encode_codec;
  int encode_channels;
  int encode_bitrate;
  bool core_only;
  bool decoder_downmix;
  double resample_ratio;
  int out_rate;
  int state_bits;

  // Encoder.
  AVCodecContext* encoder_context;
  AVAudioFifo* fifo;
  AVFrame* encoder_frame;
  AVPacket* encoder_packet;
  bool encoder_initialized;

  // Donor gaps.
  bool fill_gaps;
  bool gap_base_set;
  // The base came from the previous decoder (a codec switch mid-stream): the
  // first buffer's gap is filled once its output rate is known.
  bool gap_pending;
  int64_t gap_base_us;
  int64_t fed_frames;
  int64_t emitted_frames;
  int64_t last_output_time_us;

  // Codec setup kept for reopening (TrueHD reset, DTS core-only fallback).
  uint8_t* extra_data;
  int extra_data_size;
  int raw_sample_rate;
  int raw_channel_count;
};

struct OutputCursor {
  uint8_t* base;
  int size;
  int written;
};

static jmethodID growOutputBufferMethod;

struct GrowOutputBufferCallback {
  uint8_t* operator()(int requiredSize) const;

  JNIEnv* env;
  jobject thiz;
  jobject decoderOutputBuffer;
};

const AVCodec* getCodecByName(JNIEnv* env, jstring codecName);
DecoderContext* createContext(JNIEnv* env, const AVCodec* codec,
                              jbyteArray extraData, jint rawSampleRate,
                              jint rawChannelCount, jint outputChannelCount,
                              jstring requestedOutputLayoutName,
                              jboolean outputFloat, jint encodeCodec,
                              jint encodeChannels, jint encodeBitrate,
                              jboolean coreOnly, jboolean decoderDownmix,
                              jdouble resampleRatio, jboolean fillGaps);
bool openCodec(DecoderContext* decoderContext);
int decodePacket(DecoderContext* decoderContext, AVPacket* packet,
                 OutputCursor* out, jint userCenterMixLevelDb,
                 jboolean downmixNormalizationEnabled, jfloat lfeMixLevel,
                 int64_t timeUs, GrowOutputBufferCallback growBuffer);
int configureResampler(DecoderContext* decoderContext, AVFrame* frame,
                       jint userCenterMixLevelDb,
                       jboolean downmixNormalizationEnabled,
                       jfloat lfeMixLevel);
int transformError(int errorNumber);
void logError(const char* functionName, int errorNumber);
void releaseContext(DecoderContext* decoderContext);
void clearResampler(DecoderContext* decoderContext);
void resetGaps(DecoderContext* decoderContext);
void resetLimiter(AudioLimiter* limiter);
float getLimiterGain(AudioLimiter* limiter, float highestSample);
void limitInterleavedFloat(AudioLimiter* limiter, float* samples,
                           int frameCount, int channelCount, int sampleRate);
void limitPlanarFloat(AudioLimiter* limiter, uint8_t** samples, int frameCount,
                      int channelCount, int sampleRate);
bool copyChannelLayout(const AVChannelLayout* source,
                       AVChannelLayout* destination);
bool channelLayoutsEqual(const AVChannelLayout* left,
                         const AVChannelLayout* right);
bool getInputChannelLayout(AVCodecContext* codecContext, AVFrame* frame,
                           AVChannelLayout* inputLayout);
bool getOutputChannelLayout(DecoderContext* decoderContext,
                            const AVChannelLayout* inputLayout,
                            AVChannelLayout* outputLayout);
bool applyRequestedOutputLayout(DecoderContext* decoderContext,
                                AVChannelLayout* outputLayout);
double getAdjustedCenterMixLevel(AVFrame* frame, jint userCenterMixLevelDb,
                                 bool isDownmixActive);

static bool isDts(const DecoderContext* c) {
  return c->codec && c->codec->id == AV_CODEC_ID_DTS;
}

static bool isTrueHdOrMlp(const DecoderContext* c) {
  return c->codec && (c->codec->id == AV_CODEC_ID_TRUEHD ||
                      c->codec->id == AV_CODEC_ID_MLP);
}

/** Encoder rate: the source rate when AC3 has it (32/44.1/48 kHz), else 48 kHz. */
static int encoderSampleRate(int sourceRate) {
  return sourceRate == 32000 || sourceRate == 44100 || sourceRate == 48000
             ? sourceRate
             : 48000;
}

/** E-AC3 at six blocks per frame tops out at 2048 words per 1536 samples. */
static int encoderBitrate(int codec, int bitrate, int sampleRate) {
  if (codec == ENCODE_EAC3) {
    int64_t max = (int64_t)sampleRate * 64 / 3;
    if (bitrate > max) return (int)max;
  }
  return bitrate;
}

/** Channels the output carries (0 = not known yet). */
static int outputChannels(const DecoderContext* c) {
  if (c->encode_codec != ENCODE_NONE) return c->encode_channels;
  return c->has_output_layout ? c->output_layout.nb_channels : 0;
}

jint JNI_OnLoad(JavaVM* vm, void* reserved) {
  JNIEnv* env;
  if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
    LOGE("JNI_OnLoad: GetEnv failed");
    return -1;
  }
  jclass clazz =
      env->FindClass("androidx/media3/decoder/ffmpeg/FfmpegAudioDecoder");
  if (!clazz) {
    LOGE("JNI_OnLoad: FindClass failed");
    return -1;
  }
  growOutputBufferMethod =
      env->GetMethodID(clazz, "growOutputBuffer",
                       "(Landroidx/media3/decoder/"
                       "SimpleDecoderOutputBuffer;I)Ljava/nio/ByteBuffer;");
  if (!growOutputBufferMethod) {
    LOGE("JNI_OnLoad: GetMethodID failed");
    return -1;
  }
  return JNI_VERSION_1_6;
}

LIBRARY_FUNC(jstring, ffmpegGetVersion) {
  return env->NewStringUTF(LIBAVCODEC_IDENT);
}

LIBRARY_FUNC(jint, ffmpegGetInputBufferPaddingSize) {
  return (jint)AV_INPUT_BUFFER_PADDING_SIZE;
}

LIBRARY_FUNC(jboolean, ffmpegHasDecoder, jstring codecName) {
  return getCodecByName(env, codecName) != NULL;
}

LIBRARY_FUNC(jboolean, ffmpegHasEncoder, jstring codecName) {
  if (!codecName) return false;
  const char* name = env->GetStringUTFChars(codecName, NULL);
  const AVCodec* codec = avcodec_find_encoder_by_name(name);
  env->ReleaseStringUTFChars(codecName, name);
  return codec != NULL;
}

AUDIO_DECODER_FUNC(jlong, ffmpegInitialize, jstring codecName,
                   jbyteArray extraData, jint rawSampleRate,
                   jint rawChannelCount, jint outputChannelCount,
                   jstring requestedOutputLayoutName, jboolean outputFloat,
                   jint encodeCodec, jint encodeChannels, jint encodeBitrate,
                   jboolean coreOnly, jboolean decoderDownmix,
                   jdouble resampleRatio, jboolean fillGaps) {
  const AVCodec* codec = getCodecByName(env, codecName);
  if (!codec) {
    LOGE("Codec not found.");
    return 0L;
  }
  return (jlong)createContext(env, codec, extraData, rawSampleRate,
                              rawChannelCount, outputChannelCount,
                              requestedOutputLayoutName, outputFloat,
                              encodeCodec, encodeChannels, encodeBitrate,
                              coreOnly, decoderDownmix, resampleRatio,
                              fillGaps);
}

AUDIO_DECODER_FUNC(jint, ffmpegDecode, jlong context, jobject inputData,
                   jint inputSize, jobject decoderOutputBuffer,
                   jobject outputData, jint outputSize,
                   jint userCenterMixLevelDb,
                   jboolean downmixNormalizationEnabled, jfloat lfeMixLevel,
                   jlong timeUs) {
  if (!context) {
    LOGE("Context must be non-NULL.");
    return -1;
  }
  if (!inputData || !decoderOutputBuffer || !outputData) {
    LOGE("Input and output buffers must be non-NULL.");
    return -1;
  }
  if (inputSize < 0) {
    LOGE("Invalid input buffer size: %d.", inputSize);
    return -1;
  }
  if (outputSize < 0) {
    LOGE("Invalid output buffer length: %d", outputSize);
    return -1;
  }
  uint8_t* inputBuffer = (uint8_t*)env->GetDirectBufferAddress(inputData);
  uint8_t* outputBuffer = (uint8_t*)env->GetDirectBufferAddress(outputData);
  AVPacket* packet = av_packet_alloc();
  if (!packet) {
    LOGE("Failed to allocate packet.");
    return -1;
  }
  packet->data = inputBuffer;
  packet->size = inputSize;
  OutputCursor out = {outputBuffer, outputSize, 0};
  const int ret = decodePacket(
      (DecoderContext*)context, packet, &out, userCenterMixLevelDb,
      downmixNormalizationEnabled, lfeMixLevel, (int64_t)timeUs,
      GrowOutputBufferCallback{env, thiz, decoderOutputBuffer});
  av_packet_free(&packet);
  return ret;
}

uint8_t* GrowOutputBufferCallback::operator()(int requiredSize) const {
  jobject newOutputData = env->CallObjectMethod(
      thiz, growOutputBufferMethod, decoderOutputBuffer, requiredSize);
  if (env->ExceptionCheck()) {
    LOGE("growOutputBuffer() failed");
    env->ExceptionDescribe();
    return nullptr;
  }
  return static_cast<uint8_t*>(env->GetDirectBufferAddress(newOutputData));
}

AUDIO_DECODER_FUNC(jint, ffmpegGetChannelCount, jlong context) {
  if (!context) {
    LOGE("Context must be non-NULL.");
    return -1;
  }
  DecoderContext* decoderContext = (DecoderContext*)context;
  if (decoderContext->encode_codec != ENCODE_NONE) {
    return decoderContext->encode_channels;
  }
  if (decoderContext->has_output_layout) {
    return decoderContext->output_layout.nb_channels;
  }
  if (decoderContext->requested_output_channel_count > 0) {
    return decoderContext->requested_output_channel_count;
  }
  return decoderContext->codec_context->ch_layout.nb_channels;
}

AUDIO_DECODER_FUNC(jint, ffmpegGetSampleRate, jlong context) {
  if (!context) {
    LOGE("Context must be non-NULL.");
    return -1;
  }
  DecoderContext* decoderContext = (DecoderContext*)context;
  if (decoderContext->out_rate > 0) return decoderContext->out_rate;
  int rate = decoderContext->codec_context->sample_rate;
  return decoderContext->encode_codec != ENCODE_NONE ? encoderSampleRate(rate)
                                                     : rate;
}

AUDIO_DECODER_FUNC(jint, ffmpegGetState, jlong context) {
  return context ? ((DecoderContext*)context)->state_bits : 0;
}

AUDIO_DECODER_FUNC(jlong, ffmpegGetOutputTimeUs, jlong context) {
  return context ? (jlong)((DecoderContext*)context)->last_output_time_us
                 : (jlong)TIME_UNSET;
}

// Where the output stands on the input timeline (donor gaps), or TIME_UNSET:
// the next decoder of the same stream starts its gap check there.
AUDIO_DECODER_FUNC(jlong, ffmpegGetExpectedTimeUs, jlong context) {
  DecoderContext* c = (DecoderContext*)context;
  if (!c || !c->fill_gaps || !c->gap_base_set || c->out_rate <= 0) {
    return (jlong)TIME_UNSET;
  }
  return (jlong)(c->gap_base_us + c->fed_frames * 1000000LL / c->out_rate);
}

// A codec switch mid-stream: carry on from the previous decoder's end, so the
// first buffer's gap becomes silence too.
AUDIO_DECODER_FUNC(void, ffmpegSetGapBase, jlong context, jlong timeUs) {
  DecoderContext* c = (DecoderContext*)context;
  if (!c || !c->fill_gaps || timeUs == TIME_UNSET) return;
  c->gap_base_set = true;
  c->gap_pending = false;
  c->gap_base_us = timeUs;
  c->fed_frames = 0;
  c->emitted_frames = 0;
}

AUDIO_DECODER_FUNC(jlong, ffmpegReset, jlong jContext, jbyteArray extraData) {
  (void)extraData;  // The context keeps its own copy.
  DecoderContext* decoderContext = (DecoderContext*)jContext;
  if (!decoderContext || !decoderContext->codec_context) {
    LOGE("Tried to reset without a context.");
    return 0L;
  }
  if (decoderContext->codec->id == AV_CODEC_ID_TRUEHD) {
    // TrueHD keeps state across flushes that avcodec_flush_buffers() leaves:
    // reopen the decoder with the same setup.
    avcodec_free_context(&decoderContext->codec_context);
    if (!openCodec(decoderContext)) {
      releaseContext(decoderContext);
      return 0L;
    }
  } else {
    avcodec_flush_buffers(decoderContext->codec_context);
  }
  clearResampler(decoderContext);
  resetLimiter(&decoderContext->limiter);
  resetGaps(decoderContext);
  return (jlong)decoderContext;
}

AUDIO_DECODER_FUNC(void, ffmpegRelease, jlong context) {
  if (context) {
    releaseContext((DecoderContext*)context);
  }
}

const AVCodec* getCodecByName(JNIEnv* env, jstring codecName) {
  if (!codecName) {
    return NULL;
  }
  const char* codecNameChars = env->GetStringUTFChars(codecName, NULL);
  const AVCodec* codec = avcodec_find_decoder_by_name(codecNameChars);
  env->ReleaseStringUTFChars(codecName, codecNameChars);
  return codec;
}

/** Opens decoderContext->codec_context from the kept setup. */
bool openCodec(DecoderContext* decoderContext) {
  const AVCodec* codec = decoderContext->codec;
  AVCodecContext* codecContext = avcodec_alloc_context3(codec);
  if (!codecContext) {
    LOGE("Failed to allocate codec context.");
    return false;
  }
  if (decoderContext->extra_data) {
    codecContext->extradata = (uint8_t*)av_mallocz(
        decoderContext->extra_data_size + AV_INPUT_BUFFER_PADDING_SIZE);
    if (!codecContext->extradata) {
      LOGE("Failed to allocate extradata.");
      avcodec_free_context(&codecContext);
      return false;
    }
    memcpy(codecContext->extradata, decoderContext->extra_data,
           decoderContext->extra_data_size);
    codecContext->extradata_size = decoderContext->extra_data_size;
  }
  if (codec->id >= AV_CODEC_ID_FIRST_AUDIO && codec->id < AV_CODEC_ID_ADPCM_IMA_QT) {
    // PCM (mu-law, A-law and raw): the stream carries no rate or layout.
    codecContext->sample_rate = decoderContext->raw_sample_rate;
    av_channel_layout_default(&codecContext->ch_layout,
                              decoderContext->raw_channel_count);
  }
  codecContext->err_recognition = AV_EF_IGNORE_ERR;
  if (isDts(decoderContext)) {
    if (decoderContext->core_only) {
      // The core is the backward-compatible 5.1/2.0 mix and already carries
      // more than AC3 640k: skipping XLL saves most of the CPU on DTS-HD MA.
      av_opt_set_int(codecContext->priv_data, "core_only", 1, 0);
    } else {
      // A corrupt HD extension must surface as an error: the decoder is then
      // reopened core-only (see decodePacket) instead of playing garbage.
      codecContext->err_recognition = AV_EF_EXPLODE;
    }
  }
  if (decoderContext->decoder_downmix && isTrueHdOrMlp(decoderContext)) {
    int channels = decoderContext->encode_codec != ENCODE_NONE
                       ? decoderContext->encode_channels
                       : decoderContext->requested_output_channel_count;
    if (channels > 0) {
      // TrueHD/MLP: decode only the substream authored for this width.
      AVChannelLayout target = {};
      av_channel_layout_default(&target, channels);
      av_opt_set_chlayout(codecContext->priv_data, "downmix", &target, 0);
      av_channel_layout_uninit(&target);
    }
  }
  int result = avcodec_open2(codecContext, codec, NULL);
  if (result < 0) {
    logError("avcodec_open2", result);
    avcodec_free_context(&codecContext);
    return false;
  }
  decoderContext->codec_context = codecContext;
  return true;
}

DecoderContext* createContext(JNIEnv* env, const AVCodec* codec,
                              jbyteArray extraData, jint rawSampleRate,
                              jint rawChannelCount, jint outputChannelCount,
                              jstring requestedOutputLayoutName,
                              jboolean outputFloat, jint encodeCodec,
                              jint encodeChannels, jint encodeBitrate,
                              jboolean coreOnly, jboolean decoderDownmix,
                              jdouble resampleRatio, jboolean fillGaps) {
  DecoderContext* decoderContext =
      static_cast<DecoderContext*>(calloc(1, sizeof(DecoderContext)));
  if (!decoderContext) {
    LOGE("Failed to allocate decoder context.");
    return NULL;
  }
  decoderContext->codec = codec;
  resetLimiter(&decoderContext->limiter);
  decoderContext->output_sample_format =
      outputFloat ? OUTPUT_FORMAT_PCM_FLOAT : OUTPUT_FORMAT_PCM_16BIT;
  decoderContext->requested_output_channel_count = outputChannelCount;
  decoderContext->encode_codec =
      encodeCodec == ENCODE_AC3 || encodeCodec == ENCODE_EAC3 ? encodeCodec
                                                              : ENCODE_NONE;
  decoderContext->encode_channels = encodeChannels == 2 ? 2 : 6;
  decoderContext->encode_bitrate = encodeBitrate > 0 ? encodeBitrate : 640000;
  decoderContext->core_only = coreOnly;
  decoderContext->decoder_downmix = decoderDownmix;
  decoderContext->resample_ratio =
      resampleRatio > 0.5 && resampleRatio < 2.0 ? resampleRatio : 1.0;
  decoderContext->fill_gaps = fillGaps;
  decoderContext->raw_sample_rate = rawSampleRate;
  decoderContext->raw_channel_count = rawChannelCount;
  resetGaps(decoderContext);
  if (requestedOutputLayoutName) {
    const char* outputLayoutNameChars =
        env->GetStringUTFChars(requestedOutputLayoutName, NULL);
    if (outputLayoutNameChars) {
      decoderContext->requested_output_layout_name =
          strdup(outputLayoutNameChars);
      env->ReleaseStringUTFChars(requestedOutputLayoutName,
                                 outputLayoutNameChars);
    }
  }
  if (extraData) {
    jsize size = env->GetArrayLength(extraData);
    decoderContext->extra_data = (uint8_t*)malloc(size > 0 ? size : 1);
    if (!decoderContext->extra_data) {
      LOGE("Failed to allocate extradata.");
      releaseContext(decoderContext);
      return NULL;
    }
    decoderContext->extra_data_size = size;
    env->GetByteArrayRegion(extraData, 0, size,
                            (jbyte*)decoderContext->extra_data);
  }
  if (!openCodec(decoderContext)) {
    releaseContext(decoderContext);
    return NULL;
  }
  return decoderContext;
}

/** Makes room for {@code bytes} more bytes at the cursor. */
static bool ensureOutput(OutputCursor* out, int bytes,
                         const GrowOutputBufferCallback& growBuffer) {
  if (out->written + bytes <= out->size) return true;
  LOGD("Output buffer size (%d) too small for output data (%d), reallocating.",
       out->size, out->written + bytes);
  out->size = out->written + bytes;
  uint8_t* newBase = growBuffer(out->size);
  if (!newBase) {
    LOGE("Failed to reallocate output buffer.");
    return false;
  }
  // growBuffer() returns the base of the replacement buffer, holding what was
  // already written during this decode call.
  out->base = newBase;
  return true;
}

/** Encodes every full encoder frame waiting in the FIFO into the output. */
static int drainEncoder(DecoderContext* c, OutputCursor* out,
                        const GrowOutputBufferCallback& growBuffer) {
  if (!c->encoder_initialized) return 0;
  const int frameSize = c->encoder_context->frame_size;
  while (av_audio_fifo_size(c->fifo) >= frameSize) {
    int ret = av_frame_make_writable(c->encoder_frame);
    if (ret < 0) {
      logError("av_frame_make_writable", ret);
      return AUDIO_DECODER_ERROR_OTHER;
    }
    av_audio_fifo_read(c->fifo, (void**)c->encoder_frame->data, frameSize);
    ret = avcodec_send_frame(c->encoder_context, c->encoder_frame);
    if (ret < 0) {
      logError("avcodec_send_frame", ret);
      return AUDIO_DECODER_ERROR_OTHER;
    }
    while (true) {
      ret = avcodec_receive_packet(c->encoder_context, c->encoder_packet);
      if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
      if (ret < 0) {
        logError("avcodec_receive_packet", ret);
        return AUDIO_DECODER_ERROR_OTHER;
      }
      int packetSize = c->encoder_packet->size;
      if (!ensureOutput(out, packetSize, growBuffer)) {
        av_packet_unref(c->encoder_packet);
        return AUDIO_DECODER_ERROR_OTHER;
      }
      memcpy(out->base + out->written, c->encoder_packet->data, packetSize);
      out->written += packetSize;
      av_packet_unref(c->encoder_packet);
    }
    c->emitted_frames += frameSize;
  }
  return 0;
}

/** Writes {@code frames} of silence at the output rate (PCM or into the encoder). */
static int writeSilence(DecoderContext* c, int64_t frames, OutputCursor* out,
                        const GrowOutputBufferCallback& growBuffer) {
  if (frames <= 0) return 0;
  int channels = outputChannels(c);
  if (channels <= 0) return 0;
  if (c->encode_codec != ENCODE_NONE) {
    if (!c->encoder_initialized) return 0;
    const int chunk = 1024;
    float* zeros = (float*)calloc(chunk, sizeof(float));
    if (!zeros) return AUDIO_DECODER_ERROR_OTHER;
    void* planes[8];
    for (int i = 0; i < channels && i < 8; i++) planes[i] = zeros;
    int64_t left = frames;
    int ret = 0;
    while (left > 0 && ret == 0) {
      int n = left > chunk ? chunk : (int)left;
      if (av_audio_fifo_write(c->fifo, planes, n) < n) {
        ret = AUDIO_DECODER_ERROR_OTHER;
        break;
      }
      c->fed_frames += n;
      left -= n;
      ret = drainEncoder(c, out, growBuffer);
    }
    free(zeros);
    return ret;
  }
  int frameBytes = av_get_bytes_per_sample(c->output_sample_format) * channels;
  int64_t bytes = frames * frameBytes;
  if (bytes > INT32_MAX / 2) return AUDIO_DECODER_ERROR_OTHER;
  if (!ensureOutput(out, (int)bytes, growBuffer)) return AUDIO_DECODER_ERROR_OTHER;
  memset(out->base + out->written, 0, (size_t)bytes);
  out->written += (int)bytes;
  c->fed_frames += frames;
  c->emitted_frames += frames;
  return 0;
}

/** The output rate and channels are known (and the encoder, when encoding). */
static bool gapReady(DecoderContext* c) {
  return c->out_rate > 0 && outputChannels(c) > 0 &&
         (c->encode_codec == ENCODE_NONE || c->encoder_initialized);
}

/**
 * Silence from where the output stands up to {@code timeUs}, when the gap is
 * 40 ms to 30 min. Past the per-call cap, *discard tells the caller to drop
 * this buffer's own audio while the silence catches up.
 */
static int fillGap(DecoderContext* c, int64_t timeUs, OutputCursor* out,
                   const GrowOutputBufferCallback& growBuffer, bool* discard) {
  int64_t expectedUs = c->gap_base_us + c->fed_frames * 1000000LL / c->out_rate;
  int64_t gapUs = timeUs - expectedUs;
  if (gapUs <= GAP_MIN_US || gapUs >= GAP_MAX_US) return 0;
  int64_t capUs = c->encode_codec != ENCODE_NONE ? SILENCE_CAP_ENCODED_US
                                                 : SILENCE_CAP_PCM_US;
  int64_t fillUs = gapUs < capUs ? gapUs : capUs;
  int result = writeSilence(c, fillUs * c->out_rate / 1000000LL, out, growBuffer);
  if (result < 0) return result;
  *discard = gapUs > capUs;
  return 0;
}

/** DTS full decode failed: reopen core-only and carry on (logged once). */
static bool fallBackToCore(DecoderContext* c) {
  if (!isDts(c) || c->core_only) return false;
  LOGE("[audio-out] DTS HD extension failed: core only");
  c->core_only = true;
  c->state_bits |= STATE_CORE_FALLBACK;
  avcodec_free_context(&c->codec_context);
  return openCodec(c);
}

int decodePacket(DecoderContext* decoderContext, AVPacket* packet,
                 OutputCursor* out, jint userCenterMixLevelDb,
                 jboolean downmixNormalizationEnabled, jfloat lfeMixLevel,
                 int64_t timeUs, GrowOutputBufferCallback growBuffer) {
  // Donor gaps: silence up to this buffer's time, so the sink sees one
  // continuous stream. Past the per-call cap this buffer's own audio is
  // dropped while the silence catches up (it would play early otherwise).
  bool discard = false;
  int64_t emittedBefore = decoderContext->emitted_frames;
  if (decoderContext->fill_gaps && timeUs != TIME_UNSET) {
    if (!decoderContext->gap_base_set) {
      decoderContext->gap_base_set = true;
      decoderContext->gap_base_us = timeUs;
      decoderContext->fed_frames = 0;
      decoderContext->emitted_frames = 0;
      emittedBefore = 0;
    } else if (gapReady(decoderContext)) {
      int result = fillGap(decoderContext, timeUs, out, growBuffer, &discard);
      if (result < 0) return result;
    } else {
      decoderContext->gap_pending = true;
    }
  }

  int result = avcodec_send_packet(decoderContext->codec_context, packet);
  if (result && result != AVERROR(EAGAIN) && fallBackToCore(decoderContext)) {
    result = avcodec_send_packet(decoderContext->codec_context, packet);
  }
  if (result) {
    logError("avcodec_send_packet", result);
    return transformError(result);
  }

  bool retried = false;
  while (true) {
    AVCodecContext* codecContext = decoderContext->codec_context;
    AVFrame* frame = av_frame_alloc();
    if (!frame) {
      LOGE("Failed to allocate output frame.");
      return AUDIO_DECODER_ERROR_INVALID_DATA;
    }
    result = avcodec_receive_frame(codecContext, frame);
    if (result) {
      av_frame_free(&frame);
      if (result == AVERROR(EAGAIN)) {
        break;
      }
      if (!retried && fallBackToCore(decoderContext)) {
        retried = true;
        result = avcodec_send_packet(decoderContext->codec_context, packet);
        if (result == 0) continue;
      }
      logError("avcodec_receive_frame", result);
      return transformError(result);
    }

    result = configureResampler(decoderContext, frame, userCenterMixLevelDb,
                                downmixNormalizationEnabled, lfeMixLevel);
    if (result < 0) {
      av_frame_free(&frame);
      return transformError(result);
    }
    int sampleRate =
        frame->sample_rate > 0 ? frame->sample_rate : codecContext->sample_rate;
    if (decoderContext->gap_pending && gapReady(decoderContext)) {
      // The first buffer after a codec switch: its gap from the previous
      // decoder's end, now that the output rate is known.
      decoderContext->gap_pending = false;
      result = fillGap(decoderContext, timeUs, out, growBuffer, &discard);
      if (result < 0) {
        av_frame_free(&frame);
        return result;
      }
    }
    if (discard) {
      av_frame_free(&frame);
      codecContext->sample_rate = sampleRate;
      continue;
    }
    int nbChannels = decoderContext->output_layout.nb_channels;
    int outSamples =
        swr_get_out_samples(decoderContext->resample_context, frame->nb_samples);
    if (outSamples < 0) {
      av_frame_free(&frame);
      return AUDIO_DECODER_ERROR_INVALID_DATA;
    }
    if (decoderContext->encode_codec != ENCODE_NONE) {
      uint8_t** converted = (uint8_t**)calloc(nbChannels, sizeof(uint8_t*));
      bool allocated = converted != NULL;
      for (int i = 0; allocated && i < nbChannels; i++) {
        converted[i] = (uint8_t*)malloc((outSamples > 0 ? outSamples : 1) * sizeof(float));
        allocated = converted[i] != NULL;
      }
      int convertedSamples =
          allocated ? swr_convert(decoderContext->resample_context, converted,
                                  outSamples, (const uint8_t**)frame->data,
                                  frame->nb_samples)
                    : AVERROR(ENOMEM);
      av_frame_free(&frame);
      if (convertedSamples > 0) {
        if (decoderContext->downmix_active) {
          limitPlanarFloat(&decoderContext->limiter, converted,
                           convertedSamples, nbChannels,
                           decoderContext->out_rate);
        }
        av_audio_fifo_write(decoderContext->fifo, (void**)converted,
                            convertedSamples);
        decoderContext->fed_frames += convertedSamples;
      }
      for (int i = 0; converted && i < nbChannels; i++) free(converted[i]);
      free(converted);
      if (convertedSamples < 0) {
        logError("swr_convert", convertedSamples);
        return AUDIO_DECODER_ERROR_INVALID_DATA;
      }
      result = drainEncoder(decoderContext, out, growBuffer);
      if (result < 0) return result;
    } else {
      int outSampleSize =
          av_get_bytes_per_sample(decoderContext->output_sample_format);
      int bufferOutSize = outSampleSize * nbChannels * outSamples;
      if (!ensureOutput(out, bufferOutSize, growBuffer)) {
        av_frame_free(&frame);
        return AUDIO_DECODER_ERROR_OTHER;
      }
      uint8_t* outputBuffer = out->base + out->written;
      int convertedSamples =
          swr_convert(decoderContext->resample_context, &outputBuffer,
                      outSamples, (const uint8_t**)frame->data,
                      frame->nb_samples);
      av_frame_free(&frame);
      if (convertedSamples < 0) {
        logError("swr_convert", convertedSamples);
        return AUDIO_DECODER_ERROR_INVALID_DATA;
      }
      if (decoderContext->downmix_active &&
          decoderContext->output_sample_format == AV_SAMPLE_FMT_FLT) {
        limitInterleavedFloat(&decoderContext->limiter,
                              reinterpret_cast<float*>(outputBuffer),
                              convertedSamples, nbChannels,
                              decoderContext->out_rate);
      }
      out->written += outSampleSize * nbChannels * convertedSamples;
      decoderContext->fed_frames += convertedSamples;
      decoderContext->emitted_frames += convertedSamples;
    }
    codecContext->sample_rate = sampleRate;
  }
  decoderContext->last_output_time_us =
      decoderContext->fill_gaps && decoderContext->gap_base_set &&
              decoderContext->out_rate > 0
          ? decoderContext->gap_base_us +
                emittedBefore * 1000000LL / decoderContext->out_rate
          : TIME_UNSET;
  return out->written;
}

static int initEncoder(DecoderContext* c, const AVChannelLayout* layout) {
  const AVCodec* encoder = avcodec_find_encoder(
      c->encode_codec == ENCODE_EAC3 ? AV_CODEC_ID_EAC3 : AV_CODEC_ID_AC3);
  if (!encoder) {
    LOGE("AC3/E-AC3 encoder not found. Check FFmpeg build options.");
    return AUDIO_DECODER_ERROR_OTHER;
  }
  AVCodecContext* enc = avcodec_alloc_context3(encoder);
  if (!enc) {
    LOGE("Failed to allocate encoder context.");
    return AUDIO_DECODER_ERROR_OTHER;
  }
  enc->sample_fmt = AV_SAMPLE_FMT_FLTP;
  enc->sample_rate = c->out_rate;
  AVRational timeBase = {1, c->out_rate};
  enc->time_base = timeBase;
  av_channel_layout_copy(&enc->ch_layout, layout);
  enc->bit_rate = encoderBitrate(c->encode_codec, c->encode_bitrate, c->out_rate);
  int ret = avcodec_open2(enc, encoder, NULL);
  if (ret < 0) {
    logError("avcodec_open2 (encoder)", ret);
    avcodec_free_context(&enc);
    return AUDIO_DECODER_ERROR_OTHER;
  }
  c->encoder_context = enc;
  c->fifo = av_audio_fifo_alloc(enc->sample_fmt, enc->ch_layout.nb_channels,
                                ENCODER_FIFO_FRAMES);
  c->encoder_frame = av_frame_alloc();
  c->encoder_packet = av_packet_alloc();
  if (!c->fifo || !c->encoder_frame || !c->encoder_packet) {
    LOGE("Failed to allocate the encoder queue.");
    return AUDIO_DECODER_ERROR_OTHER;  // clearResampler() frees what exists
  }
  c->encoder_frame->nb_samples = enc->frame_size > 0 ? enc->frame_size : 1536;
  c->encoder_frame->format = enc->sample_fmt;
  c->encoder_frame->sample_rate = enc->sample_rate;
  av_channel_layout_copy(&c->encoder_frame->ch_layout, &enc->ch_layout);
  ret = av_frame_get_buffer(c->encoder_frame, 0);
  if (ret < 0) {
    logError("av_frame_get_buffer (encoder)", ret);
    return AUDIO_DECODER_ERROR_OTHER;
  }
  c->encoder_initialized = true;
  LOGI("[audio-out] encoder %s %d ch %d Hz %lld b/s", encoder->name,
       enc->ch_layout.nb_channels, enc->sample_rate, (long long)enc->bit_rate);
  return 0;
}

int configureResampler(DecoderContext* decoderContext, AVFrame* frame,
                       jint userCenterMixLevelDb,
                       jboolean downmixNormalizationEnabled,
                       jfloat lfeMixLevel) {
  AVCodecContext* codecContext = decoderContext->codec_context;
  AVChannelLayout inputLayout = {};
  if (!getInputChannelLayout(codecContext, frame, &inputLayout)) {
    LOGE("Unable to resolve input channel layout.");
    return AUDIO_DECODER_ERROR_OTHER;
  }

  AVChannelLayout outputLayout = {};
  if (decoderContext->encode_codec != ENCODE_NONE) {
    av_channel_layout_default(&outputLayout, decoderContext->encode_channels);
    decoderContext->output_sample_format = AV_SAMPLE_FMT_FLTP;
  } else if (!getOutputChannelLayout(decoderContext, &inputLayout,
                                     &outputLayout)) {
    av_channel_layout_uninit(&inputLayout);
    LOGE("Unable to resolve output channel layout.");
    return AUDIO_DECODER_ERROR_OTHER;
  }

  int inputSampleRate =
      frame->sample_rate > 0 ? frame->sample_rate : codecContext->sample_rate;
  AVSampleFormat inputSampleFormat = (AVSampleFormat)frame->format;
  bool isDownmixActive = outputLayout.nb_channels < inputLayout.nb_channels;
  bool applyNormalization = isDownmixActive && downmixNormalizationEnabled;
  double centerMixLevel =
      getAdjustedCenterMixLevel(frame, userCenterMixLevelDb, isDownmixActive);
  // swresample only uses this when the output layout has no LFE channel.
  double lfeLevel = isDownmixActive && lfeMixLevel > 0.0f ? lfeMixLevel : 0.0;

  bool needsReconfigure =
      !decoderContext->resample_context || !decoderContext->has_input_layout ||
      !decoderContext->has_output_layout ||
      !channelLayoutsEqual(&decoderContext->input_layout, &inputLayout) ||
      !channelLayoutsEqual(&decoderContext->output_layout, &outputLayout) ||
      codecContext->sample_fmt != inputSampleFormat ||
      decoderContext->resampler_in_rate != inputSampleRate ||
      decoderContext->downmix_normalization_enabled != applyNormalization ||
      (!decoderContext->has_center_mix_level && isDownmixActive) ||
      (decoderContext->has_center_mix_level != isDownmixActive) ||
      (isDownmixActive &&
       fabs(decoderContext->center_mix_level - centerMixLevel) > 0.000001) ||
      fabs(decoderContext->lfe_mix_level - lfeLevel) > 0.000001;

  if (!needsReconfigure) {
    av_channel_layout_uninit(&inputLayout);
    av_channel_layout_uninit(&outputLayout);
    return 0;
  }

  // The encoder survives a resampler change when its setup does not move
  // (a DTS core-only fallback narrows the input, not the output).
  int outRate = decoderContext->encode_codec != ENCODE_NONE
                    ? encoderSampleRate(inputSampleRate)
                    : inputSampleRate;
  bool keepEncoder = decoderContext->encoder_initialized &&
                     decoderContext->out_rate == outRate;
  AVCodecContext* keptEncoder = NULL;
  AVAudioFifo* keptFifo = NULL;
  AVFrame* keptFrame = NULL;
  AVPacket* keptPacket = NULL;
  if (keepEncoder) {
    keptEncoder = decoderContext->encoder_context;
    keptFifo = decoderContext->fifo;
    keptFrame = decoderContext->encoder_frame;
    keptPacket = decoderContext->encoder_packet;
    decoderContext->encoder_context = NULL;
    decoderContext->fifo = NULL;
    decoderContext->encoder_frame = NULL;
    decoderContext->encoder_packet = NULL;
  }
  clearResampler(decoderContext);
  if (keepEncoder) {
    decoderContext->encoder_context = keptEncoder;
    decoderContext->fifo = keptFifo;
    decoderContext->encoder_frame = keptFrame;
    decoderContext->encoder_packet = keptPacket;
    decoderContext->encoder_initialized = true;
  }

  // Donor speed: file time = ratio * donor time (DoaMapa's k), so the input
  // is declared at rate/ratio and the output plays ratio times as long, pitch
  // following (Tizen makes 48 kHz * k samples and takes them as 48 kHz).
  int swrInRate = inputSampleRate;
  if (fabs(decoderContext->resample_ratio - 1.0) > 1e-9) {
    swrInRate = (int)lround(inputSampleRate / decoderContext->resample_ratio);
  }

  SwrContext* resampleContext = NULL;
  int result = swr_alloc_set_opts2(
      &resampleContext, &outputLayout, decoderContext->output_sample_format,
      outRate, &inputLayout, inputSampleFormat, swrInRate, 0, NULL);
  if (result < 0) {
    logError("swr_alloc_set_opts2", result);
    av_channel_layout_uninit(&inputLayout);
    av_channel_layout_uninit(&outputLayout);
    return result;
  }

  if (isDownmixActive) {
    av_opt_set_double(resampleContext, "center_mix_level", centerMixLevel, 0);
    if (lfeLevel > 0.0) {
      av_opt_set_double(resampleContext, "lfe_mix_level", lfeLevel, 0);
    }
    if ((decoderContext->output_sample_format == AV_SAMPLE_FMT_FLT ||
         decoderContext->output_sample_format == AV_SAMPLE_FMT_FLTP) &&
        (inputSampleFormat == AV_SAMPLE_FMT_FLT ||
         inputSampleFormat == AV_SAMPLE_FMT_FLTP) &&
        applyNormalization) {
      av_opt_set_double(resampleContext, "rematrix_maxval", 1.0, 0);
    }
  }

  result = swr_init(resampleContext);
  if (result < 0) {
    logError("swr_init", result);
    swr_free(&resampleContext);
    av_channel_layout_uninit(&inputLayout);
    av_channel_layout_uninit(&outputLayout);
    return result;
  }

  decoderContext->resample_context = resampleContext;
  decoderContext->resampler_in_rate = inputSampleRate;
  copyChannelLayout(&inputLayout, &decoderContext->input_layout);
  copyChannelLayout(&outputLayout, &decoderContext->output_layout);
  decoderContext->has_input_layout = true;
  decoderContext->has_output_layout = true;
  decoderContext->center_mix_level = centerMixLevel;
  decoderContext->lfe_mix_level = lfeLevel;
  decoderContext->downmix_normalization_enabled = applyNormalization;
  decoderContext->has_center_mix_level = isDownmixActive;
  decoderContext->downmix_active = isDownmixActive;
  decoderContext->limiter.sample_rate =
      outRate > 0 ? static_cast<float>(outRate) : LIMITER_DEFAULT_SAMPLE_RATE;
  if (decoderContext->out_rate > 0 && decoderContext->out_rate != outRate) {
    // The output timeline restarts at the next buffer.
    resetGaps(decoderContext);
  }
  decoderContext->out_rate = outRate;

  if (decoderContext->encode_codec != ENCODE_NONE &&
      !decoderContext->encoder_initialized) {
    int ret = initEncoder(decoderContext, &outputLayout);
    if (ret < 0) {
      av_channel_layout_uninit(&inputLayout);
      av_channel_layout_uninit(&outputLayout);
      return ret;
    }
  }

  av_channel_layout_uninit(&inputLayout);
  av_channel_layout_uninit(&outputLayout);
  return 0;
}

void clearResampler(DecoderContext* decoderContext) {
  if (!decoderContext) {
    return;
  }
  if (decoderContext->resample_context) {
    swr_free(&decoderContext->resample_context);
  }
  if (decoderContext->has_input_layout) {
    av_channel_layout_uninit(&decoderContext->input_layout);
    decoderContext->has_input_layout = false;
  }
  if (decoderContext->has_output_layout) {
    av_channel_layout_uninit(&decoderContext->output_layout);
    decoderContext->has_output_layout = false;
  }
  decoderContext->resampler_in_rate = 0;
  decoderContext->downmix_normalization_enabled = false;
  decoderContext->lfe_mix_level = 0.0;
  decoderContext->has_center_mix_level = false;
  decoderContext->downmix_active = false;

  // The encoder restarts with the resampler (new parameters after a reset).
  if (decoderContext->encoder_context) {
    avcodec_free_context(&decoderContext->encoder_context);
  }
  if (decoderContext->fifo) {
    av_audio_fifo_free(decoderContext->fifo);
    decoderContext->fifo = nullptr;
  }
  if (decoderContext->encoder_frame) {
    av_frame_free(&decoderContext->encoder_frame);
  }
  if (decoderContext->encoder_packet) {
    av_packet_free(&decoderContext->encoder_packet);
  }
  decoderContext->encoder_initialized = false;
}

void resetGaps(DecoderContext* decoderContext) {
  decoderContext->gap_base_set = false;
  decoderContext->gap_pending = false;
  decoderContext->gap_base_us = 0;
  decoderContext->fed_frames = 0;
  decoderContext->emitted_frames = 0;
  decoderContext->last_output_time_us = TIME_UNSET;
}

void releaseContext(DecoderContext* decoderContext) {
  if (!decoderContext) {
    return;
  }
  clearResampler(decoderContext);
  free(decoderContext->requested_output_layout_name);
  free(decoderContext->extra_data);
  if (decoderContext->codec_context) {
    avcodec_free_context(&decoderContext->codec_context);
  }
  free(decoderContext);
}

int transformError(int errorNumber) {
  return errorNumber == AVERROR_INVALIDDATA ? AUDIO_DECODER_ERROR_INVALID_DATA
                                            : AUDIO_DECODER_ERROR_OTHER;
}

void logError(const char* functionName, int errorNumber) {
  char* buffer = (char*)malloc(ERROR_STRING_BUFFER_LENGTH * sizeof(char));
  av_strerror(errorNumber, buffer, ERROR_STRING_BUFFER_LENGTH);
  LOGE("Error in %s: %s", functionName, buffer);
  free(buffer);
}


void resetLimiter(AudioLimiter* limiter) {
  if (!limiter) {
    return;
  }
  limiter->attenuation = 1.0f;
  limiter->sample_rate = LIMITER_DEFAULT_SAMPLE_RATE;
  limiter->hold_counter = 0;
  limiter->increase = 0.0f;
}

float getLimiterGain(AudioLimiter* limiter, float highestSample) {
  if (!limiter) {
    return 1.0f;
  }

  if (highestSample * limiter->attenuation > 1.0f) {
    limiter->attenuation = 1.0f / highestSample;
    limiter->hold_counter =
        static_cast<int>(lroundf(limiter->sample_rate * LIMITER_HOLD_SECONDS));
    limiter->increase = powf(
        fminf(highestSample, 10000.0f),
        1.0f / (LIMITER_RELEASE_SECONDS * limiter->sample_rate));
  }

  const float gain = limiter->attenuation;
  if (limiter->hold_counter > 0) {
    --limiter->hold_counter;
  } else if (limiter->increase > 0.0f) {
    limiter->attenuation *= limiter->increase;
    if (limiter->attenuation > 1.0f) {
      limiter->increase = 0.0f;
      limiter->attenuation = 1.0f;
    }
  }
  return gain;
}

void limitInterleavedFloat(AudioLimiter* limiter, float* samples,
                           int frameCount, int channelCount,
                           int sampleRate) {
  if (!limiter || !samples || frameCount <= 0 || channelCount <= 0) {
    return;
  }
  if (sampleRate > 0) {
    limiter->sample_rate = static_cast<float>(sampleRate);
  }

  for (int frame = 0; frame < frameCount; ++frame) {
    float* frameSamples = samples + frame * channelCount;
    float highest = 0.0f;
    for (int channel = 0; channel < channelCount; ++channel) {
      highest = fmaxf(highest, fabsf(frameSamples[channel]));
    }
    const float gain = getLimiterGain(limiter, highest);
    if (gain < 1.0f) {
      for (int channel = 0; channel < channelCount; ++channel) {
        frameSamples[channel] *= gain;
      }
    }
  }
}

void limitPlanarFloat(AudioLimiter* limiter, uint8_t** samples,
                      int frameCount, int channelCount, int sampleRate) {
  if (!limiter || !samples || frameCount <= 0 || channelCount <= 0) {
    return;
  }
  if (sampleRate > 0) {
    limiter->sample_rate = static_cast<float>(sampleRate);
  }

  for (int frame = 0; frame < frameCount; ++frame) {
    float highest = 0.0f;
    for (int channel = 0; channel < channelCount; ++channel) {
      float* channelSamples = reinterpret_cast<float*>(samples[channel]);
      highest = fmaxf(highest, fabsf(channelSamples[frame]));
    }
    const float gain = getLimiterGain(limiter, highest);
    if (gain < 1.0f) {
      for (int channel = 0; channel < channelCount; ++channel) {
        float* channelSamples = reinterpret_cast<float*>(samples[channel]);
        channelSamples[frame] *= gain;
      }
    }
  }
}


bool copyChannelLayout(const AVChannelLayout* source, AVChannelLayout* destination) {
  if (!source || !destination) {
    return false;
  }
  return av_channel_layout_copy(destination, source) >= 0;
}

bool channelLayoutsEqual(const AVChannelLayout* left, const AVChannelLayout* right) {
  if (!left || !right) {
    return false;
  }
  return av_channel_layout_compare(left, right) == 0;
}

bool getInputChannelLayout(AVCodecContext* codecContext, AVFrame* frame,
                           AVChannelLayout* inputLayout) {
  if (frame->ch_layout.nb_channels > 0) {
    return copyChannelLayout(&frame->ch_layout, inputLayout);
  }
  if (codecContext->ch_layout.nb_channels > 0) {
    return copyChannelLayout(&codecContext->ch_layout, inputLayout);
  }
  int channelCount = codecContext->ch_layout.nb_channels;
  if (channelCount <= 0) {
    return false;
  }
  av_channel_layout_default(inputLayout, channelCount);
  return inputLayout->nb_channels == channelCount;
}

bool getOutputChannelLayout(DecoderContext* decoderContext,
                            const AVChannelLayout* inputLayout,
                            AVChannelLayout* outputLayout) {
  if (decoderContext->requested_output_channel_count > 0 &&
      inputLayout->nb_channels >
          decoderContext->requested_output_channel_count) {
    return applyRequestedOutputLayout(decoderContext, outputLayout);
  }
  return copyChannelLayout(inputLayout, outputLayout);
}

bool applyRequestedOutputLayout(DecoderContext* decoderContext,
                                AVChannelLayout* outputLayout) {
  if (!decoderContext || !outputLayout) {
    return false;
  }

  if (decoderContext->requested_output_layout_name &&
      av_channel_layout_from_string(
          outputLayout, decoderContext->requested_output_layout_name) >= 0) {
    return outputLayout->nb_channels ==
        decoderContext->requested_output_channel_count;
  }

  av_channel_layout_default(outputLayout,
                            decoderContext->requested_output_channel_count);
  return outputLayout->nb_channels ==
      decoderContext->requested_output_channel_count;
}

double getAdjustedCenterMixLevel(AVFrame* frame, jint userCenterMixLevelDb,
                                 bool isDownmixActive) {
  if (!isDownmixActive) {
    return DEFAULT_CENTER_MIX_LEVEL;
  }

  double centerMixLevel = DEFAULT_CENTER_MIX_LEVEL;
  AVFrameSideData* sideData =
      av_frame_get_side_data(frame, AV_FRAME_DATA_DOWNMIX_INFO);
  if (sideData && sideData->size >= sizeof(AVDownmixInfo)) {
    AVDownmixInfo* downmixInfo = (AVDownmixInfo*)sideData->data;
    centerMixLevel = downmixInfo->center_mix_level;
  }

  if (centerMixLevel <= 0.0) {
    return centerMixLevel;
  }

  double currentDb = 20.0 * log10(centerMixLevel);
  return pow(10.0, (currentDb + userCenterMixLevelDb) / 20.0);
}
