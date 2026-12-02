package space.nuvio.nativelegacy.mkv

import org.junit.Assert.*
import org.junit.Test
import java.io.ByteArrayOutputStream
import java.util.zip.Deflater

// The Matroska fork's pure parts: zlib frames (ContentCompAlgo 0) and the Cluster
// scan behind the no-Cues seek.
class MatroskaForkTest {
    private fun deflate(data: ByteArray): ByteArray {
        val d = Deflater(); d.setInput(data); d.finish()
        val out = ByteArrayOutputStream(); val buf = ByteArray(64)
        while (!d.finished()) { val n = d.deflate(buf); out.write(buf, 0, n) }
        d.end()
        return out.toByteArray()
    }

    @Test fun zlibFrameInflates() {
        val z = MatroskaZlib()
        // An AC3-like frame and a long subtitle line: the output buffer grows past 4x.
        val frame = ByteArray(3000) { (it % 7).toByte() }
        frame[0] = 0x0B; frame[1] = 0x77
        val packed = deflate(frame)
        assertTrue(packed.size < frame.size)
        val s = z.inflate(packed, 0, packed.size)
        assertEquals(frame.size, s.limit())
        assertArrayEquals(frame, s.data.copyOf(s.limit()))
        // Reused for the next sample, with an offset.
        val ass = "Dialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,Hello".toByteArray()
        val p2 = byteArrayOf(9, 9) + deflate(ass)
        val s2 = z.inflate(p2, 2, p2.size - 2)
        assertEquals(String(ass), String(s2.data, 0, s2.limit()))
        z.release()
    }

    @Test(expected = androidx.media3.common.ParserException::class)
    fun truncatedZlibFails() {
        val packed = deflate(ByteArray(2000) { it.toByte() })
        MatroskaZlib().inflate(packed, 0, packed.size / 2)
    }

    @Test fun zlibBombIsRefused() {
        // 128 MB of zeros in one ~130 KB block: refused at MatroskaZlib.MAX_SAMPLE_BYTES (64 MB), not an OutOfMemoryError.
        val d = Deflater(9); val zero = ByteArray(1 shl 20); val out = ByteArrayOutputStream(); val buf = ByteArray(1 shl 16)
        repeat(128) { d.setInput(zero); while (!d.needsInput()) { val n = d.deflate(buf); out.write(buf, 0, n) } }
        d.finish(); while (!d.finished()) { val n = d.deflate(buf); out.write(buf, 0, n) }
        d.end()
        val bomb = out.toByteArray()
        val z = MatroskaZlib()
        try { z.inflate(bomb, 0, bomb.size); fail("a zlib bomb inflated") }
        catch (e: androidx.media3.common.ParserException) { }
        // The same instance still inflates a normal sample afterwards.
        val frame = ByteArray(3000) { (it % 5).toByte() }
        val packed = deflate(frame)
        val s = z.inflate(packed, 0, packed.size)
        assertArrayEquals(frame, s.data.copyOf(s.limit()))
        z.release()
    }

    // Cluster: ID, size (8-byte vint), [CRC-32], Timecode E7 with a 2-byte value.
    private fun cluster(timecode: Int, crc: Boolean = false): ByteArray {
        val b = ArrayList<Byte>()
        listOf(0x1F, 0x43, 0xB6, 0x75, 0x01, 0, 0, 0, 0, 0, 0x10, 0).forEach { b += it.toByte() }
        if (crc) listOf(0xBF, 0x84, 1, 2, 3, 4).forEach { b += it.toByte() }
        listOf(0xE7, 0x82, timecode shr 8, timecode and 0xFF).forEach { b += it.toByte() }
        return b.toByteArray()
    }

    @Test fun findsClustersAndSkipsFalseMatches() {
        // A stray Cluster ID inside block data (no Timecode after it) is not a Cluster.
        val stray = byteArrayOf(0x1F, 0x43, 0xB6.toByte(), 0x75, 0x81.toByte(), 0x00, 0x00)
        val data = ByteArray(100) + stray + cluster(5000) + ByteArray(50) + cluster(6000, crc = true)
        val first = MatroskaClusterSeeker.findCluster(data, 0, data.size, 1_000_000L)!!
        assertEquals(100 + stray.size, first.offset)
        assertEquals(5_000_000L, first.timeUs)      // timecode in ms at the default scale
        val second = MatroskaClusterSeeker.findCluster(data, first.offset + 4, data.size, 1_000_000L)!!
        assertEquals(6_000_000L, second.timeUs)
        assertNull(MatroskaClusterSeeker.findCluster(data, second.offset + 4, data.size, 1_000_000L))
        // A header cut by the end of the window is not taken.
        assertNull(MatroskaClusterSeeker.findCluster(data, first.offset, first.offset + 13, 1_000_000L))
    }
}
