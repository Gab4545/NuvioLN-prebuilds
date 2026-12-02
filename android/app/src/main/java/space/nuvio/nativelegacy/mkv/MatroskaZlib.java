/*
 * Nuvio. From NuvioTV's MatroskaZlibSampleDecompressor (core/player/dvmkv), GPL-3.0 like the
 * rest of the app.
 */
package space.nuvio.nativelegacy.mkv;

import static java.lang.Math.max;
import static java.lang.Math.min;

import androidx.annotation.Nullable;
import androidx.media3.common.ParserException;
import androidx.media3.common.util.ParsableByteArray;
import androidx.media3.extractor.ExtractorInput;
import java.io.IOException;
import java.util.Arrays;
import java.util.zip.DataFormatException;
import java.util.zip.Inflater;

/**
 * Inflates Matroska {@code ContentCompAlgo=0} (zlib) samples, audio and subtitles alike. The
 * buffers and the {@link Inflater} are reused across samples.
 */
public final class MatroskaZlib {

  private static final int INITIAL_CAPACITY = 512;
  /**
   * No real sample comes near this (a DTS-HD MA frame is ~6 KB, a 4K PGS frame a few MB): a larger one is a
   * broken or hostile file. Unbounded, a 1 MB zlib bomb took the whole heap (review 02/12/2026).
   */
  static final int MAX_SAMPLE_BYTES = 64 << 20;
  /** A buffer grown past this for one big sample is dropped before the next one. */
  private static final int KEEP_BYTES = 1 << 20;

  private byte[] compressed = new byte[0];
  private byte[] inflated = new byte[INITIAL_CAPACITY];
  private final ParsableByteArray sample = new ParsableByteArray();
  @Nullable private Inflater inflater;

  public void release() {
    if (inflater != null) {
      inflater.end();
      inflater = null;
    }
  }

  /** Reads {@code size} compressed bytes from {@code input} and returns the inflated sample. */
  public ParsableByteArray inflate(ExtractorInput input, int size) throws IOException {
    if (size < 0 || size > MAX_SAMPLE_BYTES) {
      throw ParserException.createForMalformedContainer(
          "Zlib Matroska sample of " + size + " bytes", /* cause= */ null);
    }
    if (compressed.length < size) {
      compressed = Arrays.copyOf(compressed, max(size, compressed.length * 2));
    }
    input.readFully(compressed, 0, size);
    return inflate(compressed, 0, size);
  }

  /** Inflates {@code length} bytes of {@code data} from {@code offset} (a whole zlib stream). */
  public ParsableByteArray inflate(byte[] data, int offset, int length) throws ParserException {
    Inflater z = inflater;
    if (z == null) {
      z = new Inflater();
      inflater = z;
    } else {
      z.reset();
    }
    z.setInput(data, offset, length);
    if (inflated.length > KEEP_BYTES) {
      inflated = new byte[INITIAL_CAPACITY];
    }
    grow((int) min(max(length * 4L, INITIAL_CAPACITY), MAX_SAMPLE_BYTES));
    int total = 0;
    try {
      while (!z.finished()) {
        if (total == inflated.length) {
          grow(inflated.length * 2);
        }
        int n = z.inflate(inflated, total, inflated.length - total);
        if (n > 0) {
          total += n;
        } else if (z.needsDictionary()) {
          throw ParserException.createForMalformedContainer(
              "Zlib sample uses a preset dictionary", /* cause= */ null);
        } else if (z.needsInput()) {
          break;
        } else {
          grow(inflated.length * 2);
        }
      }
    } catch (DataFormatException e) {
      throw ParserException.createForMalformedContainer("Bad zlib Matroska sample", e);
    }
    if (!z.finished()) {
      throw ParserException.createForMalformedContainer(
          "Truncated zlib Matroska sample", /* cause= */ null);
    }
    sample.reset(inflated, total);
    return sample;
  }

  private void grow(int capacity) throws ParserException {
    if (inflated.length >= capacity) {
      return;
    }
    if (inflated.length >= MAX_SAMPLE_BYTES) {
      throw ParserException.createForMalformedContainer(
          "Zlib Matroska sample inflates past " + (MAX_SAMPLE_BYTES >> 20) + " MB", /* cause= */ null);
    }
    inflated = Arrays.copyOf(inflated, (int) min(max(capacity, inflated.length * 2L), MAX_SAMPLE_BYTES));
  }
}
