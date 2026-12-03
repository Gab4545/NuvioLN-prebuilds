/*
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * This modified decoder module is distributed with NuvioTV under GPL-3.0-only.
 * It is based on AndroidX Media3 decoder_ffmpeg; the original Apache-2.0 notice
 * is preserved below. Additional downmix behavior was adapted from Kodi
 * (GPL-2.0-or-later). See this module's NOTICE.md for provenance details.
 *
 * Nuvio: vendored into the app (tools/android/ffmpeg-jni/NOTICE.md); the output
 * plan and the donor knobs below are Nuvio's.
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
package androidx.media3.decoder.ffmpeg;

import static com.google.common.base.Preconditions.checkNotNull;

import android.os.Handler;
import androidx.annotation.Nullable;
import androidx.media3.common.C;
import androidx.media3.common.Format;
import androidx.media3.common.MimeTypes;
import androidx.media3.common.audio.AudioProcessor;
import androidx.media3.common.util.TraceUtil;
import androidx.media3.common.util.UnstableApi;
import androidx.media3.common.util.Util;
import androidx.media3.decoder.CryptoConfig;
import androidx.media3.exoplayer.ExoPlaybackException;
import androidx.media3.exoplayer.audio.AudioRendererEventListener;
import androidx.media3.exoplayer.audio.AudioSink;
import androidx.media3.exoplayer.audio.DecoderAudioRenderer;
import androidx.media3.exoplayer.audio.DefaultAudioSink;
import androidx.media3.exoplayer.source.MediaSource;
import java.util.Locale;

/**
 * Decodes and renders audio using FFmpeg.
 *
 * <p>Nuvio: the output of each track follows an {@link OutputPlan} from the app's {@link
 * OutputPolicy} (PCM 16-bit or float with the source's channels, AC3 5.1/2.0 or E-AC3 5.1
 * re-encoded in the JNI). Donor tracks ({@link Format#id} "doa:<id>", or "1:doa:<id>" once
 * MergingMediaSource numbers them) are resampled by the donor ratio and get silence for gaps while
 * {@link #setDonorMode} is on, across codec switches within the stream too.
 */
@UnstableApi
public final class FfmpegAudioRenderer extends DecoderAudioRenderer<FfmpegAudioDecoder> {

  /** What the renderer outputs for one input format. */
  public static final class OutputPlan {
    public static final int KIND_PCM_16 = 0;
    public static final int KIND_PCM_FLOAT = 1;
    public static final int KIND_AC3 = 2;
    public static final int KIND_E_AC3 = 3;

    /** One of the {@code KIND_*} values. */
    public final int kind;

    /** Output channels; 0 = the source's (PCM: at most 8). AC3/E-AC3: 2 or 6. */
    public final int channels;

    /** AC3/E-AC3 bitrate in bits per second (0 for PCM). */
    public final int bitrate;

    /** DTS: decode the core only (the output is lossy or narrower than the source). */
    public final boolean coreOnly;

    /** TrueHD/MLP: the decoder's own downmix to {@link #channels}. */
    public final boolean decoderDownmix;

    public OutputPlan(
        int kind, int channels, int bitrate, boolean coreOnly, boolean decoderDownmix) {
      this.kind = kind;
      this.channels = channels;
      this.bitrate = bitrate;
      this.coreOnly = coreOnly;
      this.decoderDownmix = decoderDownmix;
    }

    /** 16-bit PCM with the source's channels and a full decode. */
    public static OutputPlan pcm16() {
      return new OutputPlan(KIND_PCM_16, 0, 0, false, false);
    }

    public boolean isEncoded() {
      return kind == KIND_AC3 || kind == KIND_E_AC3;
    }

    @Override
    public String toString() {
      String name;
      switch (kind) {
        case KIND_PCM_FLOAT:
          name = "pcm-float";
          break;
        case KIND_AC3:
          name = "ac3";
          break;
        case KIND_E_AC3:
          name = "eac3";
          break;
        default:
          name = "pcm16";
          break;
      }
      return String.format(
          Locale.US,
          "%s %s%s core-only=%s downmix-in-decoder=%s",
          name,
          channels > 0 ? channels + "ch" : "source-ch",
          bitrate > 0 ? " " + bitrate / 1000 + "k" : "",
          coreOnly ? "yes" : "no",
          decoderDownmix ? "yes" : "no");
    }
  }

  /** Picks the output of a track; {@code null} = 16-bit PCM with the source's channels. */
  public interface OutputPolicy {
    @Nullable
    OutputPlan planFor(Format format);
  }

  /** Receives the renderer's diagnostic lines ({@code [audio-out] ...}). */
  public interface EventLog {
    void log(String line);
  }

  /** Where the renderer's lines go (the app's log); null = nowhere. */
  @Nullable public static volatile EventLog eventLog;

  /** Prefix of {@link Format#id} for the donor's tracks (CONTRACT section 3). */
  public static final String DONOR_ID_PREFIX = "doa:";

  private static final String TAG = "FfmpegAudioRenderer";

  /** The number of input and output buffers. */
  private static final int NUM_BUFFERS = 16;

  /** The default input buffer size. */
  private static final int DEFAULT_INPUT_BUFFER_SIZE = 960 * 6;

  /** PCM output tops out at 7.1. */
  private static final int MAX_PCM_CHANNELS = 8;

  private volatile int userCenterMixLevelDb;
  private volatile boolean downmixNormalizationEnabled;
  private volatile float lfeMixLevel;
  @Nullable private volatile FfmpegAudioDecoder activeDecoder;
  @Nullable private volatile OutputPlan activePlan;
  @Nullable private volatile OutputPolicy outputPolicy;
  private volatile boolean rendererEnabled;
  private volatile boolean donorMode;
  private volatile double donorRatio = 1.0;
  // Playback thread only: the enabled stream is a donor's (its formats at onStreamChanged), so a
  // switch to the file's own codec in a "follow" stretch stays on the donor path; and whether the
  // active decoder fills gaps (its end is the next decoder's gap base).
  private boolean donorStream;
  private boolean activeDecoderDonor;

  public FfmpegAudioRenderer() {
    this(/* eventHandler= */ null, /* eventListener= */ null);
  }

  /**
   * Creates a new instance.
   *
   * @param eventHandler A handler to use when delivering events to {@code eventListener}. May be
   *     null if delivery of events is not required.
   * @param eventListener A listener of events. May be null if delivery of events is not required.
   * @param audioProcessors Optional {@link AudioProcessor}s that will process audio before output.
   */
  public FfmpegAudioRenderer(
      @Nullable Handler eventHandler,
      @Nullable AudioRendererEventListener eventListener,
      AudioProcessor... audioProcessors) {
    this(
        eventHandler,
        eventListener,
        new DefaultAudioSink.Builder().setAudioProcessors(audioProcessors).build());
  }

  /**
   * Creates a new instance.
   *
   * @param eventHandler A handler to use when delivering events to {@code eventListener}. May be
   *     null if delivery of events is not required.
   * @param eventListener A listener of events. May be null if delivery of events is not required.
   * @param audioSink The sink to which audio will be output.
   */
  public FfmpegAudioRenderer(
      @Nullable Handler eventHandler,
      @Nullable AudioRendererEventListener eventListener,
      AudioSink audioSink) {
    super(eventHandler, eventListener, audioSink);
  }

  @Override
  public String getName() {
    return TAG;
  }

  @Override
  protected void onEnabled(boolean joining, boolean mayRenderStartOfStream)
      throws ExoPlaybackException {
    super.onEnabled(joining, mayRenderStartOfStream);
    rendererEnabled = true;
  }

  @Override
  protected void onDisabled() {
    try {
      super.onDisabled();
    } finally {
      rendererEnabled = false;
      activeDecoder = null;
      activePlan = null;
      activeDecoderDonor = false;
      donorStream = false;
    }
  }

  @Override
  protected void onStreamChanged(
      Format[] formats,
      long startPositionUs,
      long offsetUs,
      MediaSource.MediaPeriodId mediaPeriodId)
      throws ExoPlaybackException {
    super.onStreamChanged(formats, startPositionUs, offsetUs, mediaPeriodId);
    boolean donor = false;
    for (Format format : formats) {
      donor |= isDonorFormat(format);
    }
    donorStream = donor;
  }

  @Override
  protected void onPositionReset(long positionUs, boolean joining) throws ExoPlaybackException {
    super.onPositionReset(positionUs, joining);
    // A seek starts a new gap base; the old one must not reach a decoder created next.
    @Nullable FfmpegAudioDecoder decoder = activeDecoder;
    if (decoder != null) {
      decoder.clearExpectedTime();
    }
  }

  /**
   * Returns whether {@code format} is one of the donor's tracks: "doa:<id>" from the donor's
   * extractor, "1:doa:<id>" in MergingMediaSource's track groups.
   */
  public static boolean isDonorFormat(Format format) {
    @Nullable String id = format.id;
    return id != null && (id.startsWith(DONOR_ID_PREFIX) || id.contains(":" + DONOR_ID_PREFIX));
  }

  /**
   * Donor knobs (CONTRACT section 3). While on, donor formats ({@link #isDonorFormat}) are always
   * decoded here (the app's platform renderer refuses them, see {@link #forcesFormat}), their PCM
   * is resampled by {@code ratio}, the donor map's k (file time = k * donor time: the output lasts
   * {@code ratio} times as long and the pitch follows; 1 = none), and gaps of more than 40 ms (up
   * to 30 min) between input timestamps become silence, also across a codec switch within the
   * donor stream (any codec FFmpeg decodes, raw PCM included). Safe from the playback thread at
   * any time; applies to decoders created after the call (the next format change or track).
   */
  public void setDonorMode(boolean on, double ratio) {
    donorRatio = ratio > 0.5 && ratio < 2.0 ? ratio : 1.0;
    donorMode = on;
  }

  /** Returns whether this renderer must decode {@code format} (a donor track in donor mode). */
  public boolean forcesFormat(Format format) {
    return donorMode && isDonorFormat(format);
  }

  /** Sets the policy that picks each track's output; null = 16-bit PCM, source channels. */
  public void setOutputPolicy(@Nullable OutputPolicy policy) {
    outputPolicy = policy;
  }

  @Override
  protected @C.FormatSupport int supportsFormatInternal(Format format) {
    String mimeType = checkNotNull(format.sampleMimeType);
    if (!FfmpegLibrary.isAvailable() || !MimeTypes.isAudio(mimeType)) {
      return C.FORMAT_UNSUPPORTED_TYPE;
    }
    if (MimeTypes.AUDIO_RAW.equals(mimeType) && !isDonorFormat(format)) {
      // Raw PCM only comes here inside a donor stream; the platform plays the file's own.
      return C.FORMAT_UNSUPPORTED_SUBTYPE;
    }
    if (!FfmpegLibrary.supportsFormat(format)) {
      return C.FORMAT_UNSUPPORTED_SUBTYPE;
    }
    if (format.channelCount <= 0 || format.sampleRate <= 0) {
      return format.cryptoType == C.CRYPTO_TYPE_NONE
          ? C.FORMAT_HANDLED
          : C.FORMAT_UNSUPPORTED_DRM;
    }
    // resolvePlan() already fell back to a PCM the sink takes when an encoded output is not.
    OutputPlan plan = resolvePlan(format);
    if (!plan.isEncoded()
        && !sinkSupportsFormat(
            Util.getPcmFormat(pcmEncoding(plan), pcmChannels(plan, format), format.sampleRate))) {
      return C.FORMAT_UNSUPPORTED_SUBTYPE;
    }
    if (format.cryptoType != C.CRYPTO_TYPE_NONE) {
      return C.FORMAT_UNSUPPORTED_DRM;
    }
    return C.FORMAT_HANDLED;
  }

  @Override
  public @AdaptiveSupport int supportsMixedMimeTypeAdaptation() {
    return ADAPTIVE_NOT_SEAMLESS;
  }

  @Override
  protected FfmpegAudioDecoder createDecoder(Format format, @Nullable CryptoConfig cryptoConfig)
      throws FfmpegDecoderException {
    TraceUtil.beginSection("createFfmpegAudioDecoder");
    int initialInputBufferSize =
        format.maxInputSize != Format.NO_VALUE ? format.maxInputSize : DEFAULT_INPUT_BUFFER_SIZE;
    OutputPlan plan = resolvePlan(format);
    @C.Encoding int outputEncoding;
    int nativeOutputChannelCount = 0;
    @Nullable String outputLayoutName = null;
    if (plan.isEncoded()) {
      outputEncoding = plan.kind == OutputPlan.KIND_AC3 ? C.ENCODING_AC3 : C.ENCODING_E_AC3;
    } else {
      outputEncoding = pcmEncoding(plan);
      int channels = pcmChannels(plan, format);
      if (format.channelCount <= 0 || channels < format.channelCount) {
        // Downmix (Stereo, a route narrower than the source, or more than 7.1).
        nativeOutputChannelCount = channels;
        outputLayoutName = channels == 2 ? "stereo" : channels == 8 ? "7.1" : null;
      }
    }
    boolean donor = donorMode && (isDonorFormat(format) || donorStream);
    // A codec switch within the donor stream: the new decoder carries on from where the previous
    // one's output stands, so the hole between them is silence too.
    @Nullable FfmpegAudioDecoder previous = activeDecoder;
    long carryUs =
        donor && activeDecoderDonor && previous != null
            ? previous.getExpectedTimeUs()
            : C.TIME_UNSET;
    FfmpegAudioDecoder decoder =
        new FfmpegAudioDecoder(
            format,
            NUM_BUFFERS,
            NUM_BUFFERS,
            initialInputBufferSize,
            nativeOutputChannelCount,
            outputLayoutName,
            outputEncoding,
            plan.isEncoded() ? plan.channels : 6,
            plan.bitrate,
            plan.coreOnly,
            plan.decoderDownmix,
            donor ? donorRatio : 1.0,
            /* fillGaps= */ donor,
            () -> log("[audio-out] DTS HD extension failed: core only"));
    decoder.setUserCenterMixLevelDb(userCenterMixLevelDb);
    decoder.setDownmixNormalizationEnabled(downmixNormalizationEnabled);
    decoder.setLfeMixLevel(lfeMixLevel);
    if (carryUs != C.TIME_UNSET) {
      decoder.setGapBase(carryUs);
    }
    activeDecoder = decoder;
    activeDecoderDonor = donor;
    activePlan = plan;
    if (donor) {
      log(
          String.format(
              Locale.US,
              "[audio-out] donor track %s %s ratio=%.6f gaps=silence%s",
              format.id,
              format.sampleMimeType,
              donorRatio,
              carryUs != C.TIME_UNSET ? " continues at " + carryUs / 1000 + " ms" : ""));
    }
    TraceUtil.endSection();
    return decoder;
  }

  @Override
  protected Format getOutputFormat(FfmpegAudioDecoder decoder) {
    checkNotNull(decoder);
    int encoding = decoder.getEncoding();
    if (encoding == C.ENCODING_AC3 || encoding == C.ENCODING_E_AC3) {
      return new Format.Builder()
          .setSampleMimeType(
              encoding == C.ENCODING_AC3 ? MimeTypes.AUDIO_AC3 : MimeTypes.AUDIO_E_AC3)
          .setChannelCount(decoder.getChannelCount())
          .setSampleRate(decoder.getSampleRate())
          .build();
    }
    return new Format.Builder()
        .setSampleMimeType(MimeTypes.AUDIO_RAW)
        .setChannelCount(decoder.getChannelCount())
        .setSampleRate(decoder.getSampleRate())
        .setPcmEncoding(encoding)
        .build();
  }

  /** Sets the center-mix offset in dB relative to FFmpeg metadata or the default (-3 dB). */
  public void setCenterMixLevelDb(int centerMixLevelDb) {
    userCenterMixLevelDb = centerMixLevelDb;
    @Nullable FfmpegAudioDecoder decoder = activeDecoder;
    if (decoder != null) {
      decoder.setUserCenterMixLevelDb(centerMixLevelDb);
    }
  }

  /** Sets whether downmix normalization should be enabled. */
  public void setDownmixNormalizationEnabled(boolean downmixNormalizationEnabled) {
    this.downmixNormalizationEnabled = downmixNormalizationEnabled;
    @Nullable FfmpegAudioDecoder decoder = activeDecoder;
    if (decoder != null) {
      decoder.setDownmixNormalizationEnabled(downmixNormalizationEnabled);
    }
  }

  /** Sets the LFE mix level used when the downmix layout has no LFE channel (0 to 1). */
  public void setLfeMixLevel(float lfeMixLevel) {
    this.lfeMixLevel = lfeMixLevel;
    @Nullable FfmpegAudioDecoder decoder = activeDecoder;
    if (decoder != null) {
      decoder.setLfeMixLevel(lfeMixLevel);
    }
  }

  /** Returns whether this renderer is the active playback path for FFmpeg audio decoding. */
  public boolean isAudioPathActive() {
    return rendererEnabled && activeDecoder != null;
  }

  /** Returns the plan of the active decoder, or null. */
  @Nullable
  public OutputPlan getActivePlan() {
    return rendererEnabled ? activePlan : null;
  }

  /**
   * The policy's plan, made playable: an encoded output needs the encoder in the native library
   * and a sink that takes the bitstream, else 16-bit PCM with the source's channels.
   */
  private OutputPlan resolvePlan(Format format) {
    @Nullable OutputPolicy policy = outputPolicy;
    @Nullable OutputPlan plan = policy != null ? policy.planFor(format) : null;
    if (plan == null) {
      return OutputPlan.pcm16();
    }
    if (plan.isEncoded()) {
      boolean ac3 = plan.kind == OutputPlan.KIND_AC3;
      int sampleRate = format.sampleRate > 0 ? encoderSampleRate(format.sampleRate) : 48000;
      Format encoded =
          new Format.Builder()
              .setSampleMimeType(ac3 ? MimeTypes.AUDIO_AC3 : MimeTypes.AUDIO_E_AC3)
              .setChannelCount(plan.channels == 2 ? 2 : 6)
              .setSampleRate(sampleRate)
              .build();
      if (!FfmpegLibrary.supportsEncoder(ac3 ? "ac3" : "eac3") || !sinkSupportsFormat(encoded)) {
        return OutputPlan.pcm16();
      }
    }
    return plan;
  }

  /** Same rule as the JNI: the source rate when AC3 has it, else 48 kHz. */
  private static int encoderSampleRate(int sourceRate) {
    return sourceRate == 32000 || sourceRate == 44100 || sourceRate == 48000 ? sourceRate : 48000;
  }

  private static @C.PcmEncoding int pcmEncoding(OutputPlan plan) {
    return plan.kind == OutputPlan.KIND_PCM_FLOAT ? C.ENCODING_PCM_FLOAT : C.ENCODING_PCM_16BIT;
  }

  private static int pcmChannels(OutputPlan plan, Format format) {
    int source = format.channelCount > 0 ? format.channelCount : MAX_PCM_CHANNELS;
    int channels = plan.channels > 0 ? Math.min(plan.channels, source) : source;
    return Math.min(channels, MAX_PCM_CHANNELS);
  }

  private static void log(String line) {
    @Nullable EventLog sink = eventLog;
    if (sink != null) {
      sink.log(line);
    }
  }
}
