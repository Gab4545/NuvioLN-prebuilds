/*
 * Nuvio. Seeking in a Matroska file without Cues, like the Tizen player (src/video_tpk.c): guess
 * the byte from the time, look for a Cluster in the next 1 MiB, correct from its timecode.
 * GPL-3.0 like the rest of the app.
 */
package space.nuvio.nativelegacy.mkv;

import static java.lang.Math.min;

import androidx.media3.common.C;
import androidx.media3.extractor.BinarySearchSeeker;
import androidx.media3.extractor.ExtractorInput;
import java.io.IOException;

/**
 * Media3's binary search over Cluster timecodes. Every result is the start of a Cluster element
 * (its ID), where MatroskaExtractor can resume; the extractor also resyncs to the next Cluster
 * after a seek in case the search ended on its floor.
 */
/* package */ final class MatroskaClusterSeeker extends BinarySearchSeeker {

  /** Bytes looked at from each guess, as on Tizen. */
  static final int SCAN_BYTES = 1 << 20;
  /** A Cluster starting at most this much before the target is taken as found. */
  private static final long TOLERANCE_US = 3_000_000;
  private static final int MINIMUM_SEARCH_RANGE_BYTES = 256 * 1024;
  private static final int CLUSTER_ID = 0x1F43B675;
  private static final int ID_TIMECODE = 0xE7;
  private static final int ID_CRC32 = 0xBF;

  MatroskaClusterSeeker(
      long timecodeScale, long durationUs, long firstClusterPosition, long endPosition) {
    super(
        new DefaultSeekTimestampConverter(),
        new ClusterTimestampSeeker(timecodeScale),
        durationUs,
        /* floorTimePosition= */ 0,
        /* ceilingTimePosition= */ durationUs + 1,
        /* floorBytePosition= */ firstClusterPosition,
        /* ceilingBytePosition= */ endPosition,
        /* approxBytesPerFrame= */ 4096,
        MINIMUM_SEARCH_RANGE_BYTES);
  }

  /** A Cluster found in a buffer: where its ID starts and its time. */
  static final class Found {
    final int offset;
    final long timeUs;

    Found(int offset, long timeUs) {
      this.offset = offset;
      this.timeUs = timeUs;
    }
  }

  /**
   * The first Cluster at or after {@code from} in {@code data[0, limit)}: its ID, a size, then a
   * Timecode (optionally after a CRC-32), which rules out most false matches. Null if none.
   */
  static Found findCluster(byte[] data, int from, int limit, long timecodeScale) {
    for (int p = from; p + 4 <= limit; p++) {
      if ((data[p] & 0xFF) != 0x1F
          || (data[p + 1] & 0xFF) != 0x43
          || (data[p + 2] & 0xFF) != 0xB6
          || (data[p + 3] & 0xFF) != 0x75) {
        continue;
      }
      long timecode = clusterTimecode(data, p + 4, limit);
      if (timecode >= 0) {
        return new Found(p, timecode * timecodeScale / 1000);
      }
    }
    return null;
  }

  /** The Timecode of a Cluster whose size vint starts at {@code p}, or -1. */
  private static long clusterTimecode(byte[] data, int p, int limit) {
    int sizeLength = vintLength(data, p, limit);
    if (sizeLength <= 0) return -1;
    p += sizeLength;
    if (p < limit && (data[p] & 0xFF) == ID_CRC32) {
      // CRC-32 element: ID, size 0x84, 4 bytes.
      if (p + 6 > limit || (data[p + 1] & 0xFF) != 0x84) return -1;
      p += 6;
    }
    if (p + 2 > limit || (data[p] & 0xFF) != ID_TIMECODE) return -1;
    int length = vintLength(data, p + 1, limit);
    if (length != 1) return -1; // Timecode sizes are written in one byte.
    int valueSize = data[p + 1] & 0x7F;
    if (valueSize < 1 || valueSize > 8 || p + 2 + valueSize > limit) return -1;
    long value = 0;
    for (int i = 0; i < valueSize; i++) {
      value = (value << 8) | (data[p + 2 + i] & 0xFF);
    }
    return value;
  }

  private static int vintLength(byte[] data, int p, int limit) {
    if (p >= limit) return -1;
    int first = data[p] & 0xFF;
    if (first == 0) return -1;
    int length = Integer.numberOfLeadingZeros(first) - 23;
    return p + length <= limit ? length : -1;
  }

  private static final class ClusterTimestampSeeker implements TimestampSeeker {
    private final long timecodeScale;
    private byte[] buffer = new byte[0];

    ClusterTimestampSeeker(long timecodeScale) {
      this.timecodeScale = timecodeScale;
    }

    @Override
    public TimestampSearchResult searchForTimestamp(ExtractorInput input, long targetTimeUs)
        throws IOException {
      long start = input.getPosition();
      long length = input.getLength();
      int bytes = (int) (length == C.LENGTH_UNSET ? SCAN_BYTES : min(SCAN_BYTES, length - start));
      if (buffer.length < bytes) buffer = new byte[bytes];
      bytes = peekUpTo(input, buffer, bytes);
      Found previous = null;
      int p = 0;
      while (true) {
        Found f = findCluster(buffer, p, bytes, timecodeScale);
        if (f == null) break;
        if (f.timeUs > targetTimeUs) {
          return previous == null
              ? TimestampSearchResult.overestimatedResult(f.timeUs, start + f.offset)
              : TimestampSearchResult.targetFoundResult(start + previous.offset);
        }
        if (f.timeUs + TOLERANCE_US > targetTimeUs) {
          return TimestampSearchResult.targetFoundResult(start + f.offset);
        }
        previous = f;
        p = f.offset + 4;
      }
      if (previous != null) {
        return TimestampSearchResult.underestimatedResult(previous.timeUs, start + previous.offset);
      }
      // No Cluster in range: treat the range as past the target (the floor is a Cluster).
      return TimestampSearchResult.overestimatedResult(targetTimeUs, start);
    }

    @Override
    public void onSeekFinished() {
      buffer = new byte[0];
    }

    private static int peekUpTo(ExtractorInput input, byte[] target, int length)
        throws IOException {
      int total = 0;
      while (total < length) {
        int n = input.peek(target, total, length - total);
        if (n == C.RESULT_END_OF_INPUT) break;
        total += n;
      }
      return total;
    }
  }
}
