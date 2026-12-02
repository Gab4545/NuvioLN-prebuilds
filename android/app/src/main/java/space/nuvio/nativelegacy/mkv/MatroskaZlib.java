/*
 * Nuvio. From NuvioTV's MatroskaZlibSampleDecompressor (core/player/dvmkv), GPL-3.0 like the
 * rest of the app.
 */
package space.nuvio.nativelegacy.mkv;

import static java.lang.Math.max;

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
    grow(max(length * 4, INITIAL_CAPACITY));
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

  private void grow(int capacity) {
    if (inflated.length < capacity) {
      inflated = Arrays.copyOf(inflated, max(capacity, inflated.length * 2));
    }
  }
}
