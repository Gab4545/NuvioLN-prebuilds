#!/usr/bin/env python3
"""ClearKey CENC fixture for tests/cenc_ts.sh (CNC Verse JioTV+, 05/12).

Turns a CLEAR fragmented MP4 (ffmpeg -movflags frag_keyframe+empty_moov+
default_base_moof, one track) into a 'cenc' (AES-CTR) encrypted one the way
DASH packagers do: encv/enca + sinf(frma, schm, tenc) in the init, and per
fragment saiz, saio and senc (8-byte IVs; video by subsample, NAL length and
header clear). FFmpeg's own muxer can't be used: its fragmented output carries
no senc per fragment. Then splits it into init.mp4 + segN.m4s and writes an
HLS media playlist with EXT-X-MAP and a ClearKey EXT-X-KEY line.

usage: cenc_fixture.py in.mp4 outdir KIDHEX KEYHEX seconds-per-segment
"""
import os
import struct
import sys

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

CONTAINERS = {b'moov', b'trak', b'mdia', b'minf', b'stbl', b'moof', b'traf', b'mvex', b'dinf', b'edts'}


def parse(b, s, e):
    out, i = [], s
    while i + 8 <= e:
        sz, t = struct.unpack('>I4s', b[i:i + 8])
        if sz < 8 or i + sz > e:
            break
        if t in CONTAINERS:
            out.append([t, parse(b, i + 8, i + sz)])
        elif t == b'stsd':
            # full box + entry count, then sample entries
            ents = parse_entries(b, i + 16, i + sz)
            out.append([t, (b[i + 8:i + 16], ents)])
        else:
            out.append([t, bytes(b[i + 8:i + sz])])
        i += sz
    return out


def parse_entries(b, s, e):
    out, i = [], s
    while i + 8 <= e:
        sz, t = struct.unpack('>I4s', b[i:i + 8])
        fixed = 78 if t in (b'avc1', b'hvc1', b'hev1', b'encv') else 28
        out.append([t, bytes(b[i + 8:i + 8 + fixed]), parse(b, i + 8 + fixed, i + sz)])
        i += sz
    return out


def ser(boxes):
    out = b''
    for t, v in boxes:
        if t == b'stsd':
            head, ents = v
            body = head
            for et, fixed, kids in ents:
                eb = fixed + ser(kids)
                body += struct.pack('>I4s', 8 + len(eb), et) + eb
        elif isinstance(v, list):
            body = ser(v)
        else:
            body = v
        out += struct.pack('>I4s', 8 + len(body), t) + body
    return out


def find(boxes, t):
    for b in boxes:
        if b[0] == t:
            return b
    return None


def box(t, body):
    return struct.pack('>I4s', 8 + len(body), t) + body


def protect_init(boxes, kid):
    stbl = find(find(find(find(find(boxes, b'moov')[1], b'trak')[1], b'mdia')[1], b'minf')[1], b'stbl')[1]
    stsd = find(stbl, b'stsd')
    ent = stsd[1][1][0]
    orig = ent[0]
    video = orig in (b'avc1', b'hvc1', b'hev1')
    ent[0] = b'encv' if video else b'enca'
    tenc = box(b'tenc', b'\x00\x00\x00\x00' + b'\x00\x00' + b'\x01\x08' + kid)
    sinf = [b'sinf', [[b'frma', orig], [b'schm', b'\x00\x00\x00\x00cenc\x00\x01\x00\x00'],
                      [b'schi', [[b'tenc', tenc[8:]]]]]]
    ent[2].append(sinf)
    return video


def nal_subsamples(sample):
    subs, i = [], 0
    while i + 4 <= len(sample):
        n = struct.unpack('>I', sample[i:i + 4])[0]
        t = sample[i + 4] & 0x1F if i + 4 < len(sample) else 0
        if 1 <= t <= 5 and n > 1:
            subs.append((5, n - 1))
        else:
            subs.append((4 + n, 0))
        i += 4 + n
    # merge clear runs (protected 0) into the next entry's clear part
    out, pend = [], 0
    for c, p in subs:
        if p == 0:
            pend += c
        else:
            out.append((pend + c, p))
            pend = 0
    if pend:
        out.append((pend, 0))
    return out


def encrypt_fragment(moof, mdat_body, mdat_off, moof_off, key, video, seq):
    traf = find(moof, b'traf')[1]
    trun = find(traf, b'trun')
    tfhd = find(traf, b'tfhd')[1]
    flags = struct.unpack('>I', trun[1][:4])[0] & 0xFFFFFF
    cnt = struct.unpack('>I', trun[1][4:8])[0]
    p = 8
    data_off = None
    if flags & 1:
        data_off = struct.unpack('>i', trun[1][p:p + 4])[0]
        p += 4
    if flags & 4:
        p += 4
    tf = struct.unpack('>I', tfhd[:4])[0] & 0xFFFFFF
    q = 8
    if tf & 1:
        q += 8
    if tf & 2:
        q += 4
    if tf & 8:
        q += 4
    default_size = struct.unpack('>I', tfhd[q:q + 4])[0] if tf & 0x10 else 0
    sizes = []
    for _ in range(cnt):
        if flags & 0x100:
            p += 4
        if flags & 0x200:
            sizes.append(struct.unpack('>I', trun[1][p:p + 4])[0])
            p += 4
        else:
            sizes.append(default_size)
        if flags & 0x400:
            p += 4
        if flags & 0x800:
            p += 4
    data = bytearray(mdat_body)
    pos = (moof_off + data_off) - (mdat_off + 8) if data_off is not None else 0
    senc_entries, aux_sizes = b'', []
    for k, sz in enumerate(sizes):
        iv = struct.pack('>Q', (seq << 16) + k + 1)
        enc = Cipher(algorithms.AES(key), modes.CTR(iv + b'\x00' * 8)).encryptor()
        s = bytes(data[pos:pos + sz])
        if video:
            subs = nal_subsamples(s)
            o, outb = 0, b''
            for c, pr in subs:
                outb += s[o:o + c] + enc.update(s[o + c:o + c + pr])
                o += c + pr
            outb += s[o:]
            ent = iv + struct.pack('>H', len(subs)) + b''.join(struct.pack('>HI', c, pr) for c, pr in subs)
        else:
            outb = enc.update(s)
            ent = iv
        data[pos:pos + sz] = outb
        senc_entries += ent
        aux_sizes.append(len(ent))
        pos += sz
    senc = struct.pack('>II', 2 if video else 0, cnt) + senc_entries
    saiz = struct.pack('>IBI', 0, 0, cnt) + bytes(aux_sizes)
    # saio is patched after layout: offset of senc's first entry from moof start
    traf.append([b'saiz', saiz])
    traf.append([b'saio', struct.pack('>III', 0, 1, 0)])
    traf.append([b'senc', senc])
    grow = len(box(b'saiz', saiz)) + 8 + 12 + len(box(b'senc', senc))
    if data_off is not None:
        t = bytearray(trun[1])
        struct.pack_into('>i', t, 8, data_off + grow)
        trun[1] = bytes(t)
    # layout: find senc offset inside the serialized moof
    raw = ser([[b'moof', moof]])
    i = raw.find(b'senc')
    off = (i - 4) + 8 + 8   # box header + version/flags + sample_count
    find(traf, b'saio')[1] = struct.pack('>III', 0, 1, off)
    return ser([[b'moof', moof]]), bytes(data)


def main():
    src, outdir, kidhex, keyhex, segdur = sys.argv[1:6]
    kid, key = bytes.fromhex(kidhex), bytes.fromhex(keyhex)
    b = open(src, 'rb').read()
    top = []
    i = 0
    while i + 8 <= len(b):
        sz, t = struct.unpack('>I4s', b[i:i + 8])
        top.append((t, i, sz))
        i += sz
    init = b''
    frags = []
    video = False
    for k, (t, off, sz) in enumerate(top):
        if t in (b'ftyp',):
            init += b[off:off + sz]
        elif t == b'moov':
            boxes = parse(b, off, off + sz)
            video = protect_init(boxes, kid)
            init += ser(boxes)
        elif t == b'moof':
            frags.append((off, sz, top[k + 1][1], top[k + 1][2]))
    os.makedirs(outdir, exist_ok=True)
    open(os.path.join(outdir, 'init.mp4'), 'wb').write(init)
    lines = ['#EXTM3U', '#EXT-X-VERSION:6', '#EXT-X-TARGETDURATION:%d' % (int(float(segdur)) + 1),
             '#EXT-X-MEDIA-SEQUENCE:0',
             '#EXT-X-KEY:METHOD=SAMPLE-AES-CTR,KEYFORMAT="urn:uuid:e2719d58-a985-b3c9-781a-b030af78d30e",'
             'KEYFORMATVERSIONS="1",URI="data:text/plain;base64,AAAA"',
             '#EXT-X-MAP:URI="init.mp4"']
    for n, (moff, msz, doff, dsz) in enumerate(frags):
        moof = parse(b, moff + 8, moff + msz)
        newmoof, data = encrypt_fragment(moof, b[doff + 8:doff + dsz], doff, moff, key, video, n)
        seg = newmoof + struct.pack('>I4s', 8 + len(data), b'mdat') + data
        open(os.path.join(outdir, 'seg%d.m4s' % n), 'wb').write(seg)
        lines += ['#EXTINF:%s,' % segdur, 'seg%d.m4s' % n]
    lines.append('#EXT-X-ENDLIST')
    open(os.path.join(outdir, 'media.m3u8'), 'w').write('\n'.join(lines) + '\n')
    # also the whole encrypted file, to check the fixture with ffmpeg alone
    with open(os.path.join(outdir, 'inteiro.mp4'), 'wb') as f:
        f.write(init)
        for n in range(len(frags)):
            f.write(open(os.path.join(outdir, 'seg%d.m4s' % n), 'rb').read())


if __name__ == '__main__':
    main()
