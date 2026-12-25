"""Dragon's Castle and Dragon's Lair music follows the Sound FX volume, not the Music volume (user 2026-12-12: "the
music slider in sound settings doesn't work on these 2 tracks"). A mistake in the game's own files, the same on the
disc:

Every race track's stream (gcn/audio/stream*.fsb, the descriptors' m_szLevelMusic) is one FSB3 sample with 4
channels of GameCube ADPCM, interleaved 2 bytes at a time (c0 c0 c1 c1 c2 c2 c3 c3). The game sets channels 0-1 to
the Music volume and channels 2-3 to the Sound FX volume (0x8006D4AC: count 0x8006FE20, per channel 0x8006FE80), so
its streams hold the music in 0-1 and the ambience in 2-3. The two Dragon streams (the only ones named
mus_ingame_*.wav, not str_rNN_amb_01.wav) have them the other way round: mean ADPCM scale per channel 3.8 / 3.8 /
7.0 / 7.1 on Dragon's Lair, 5.0 / 5.0 / 6.4 / 6.4 on Dragon's Castle, against e.g. 6.2 / 6.1 / 4.2 / 4.3 on Forest.

The overlay (packbuild.py) gets copies with the pairs swapped back: in every 8-byte group the two halves trade
places, and so do the per-channel header blocks (46 bytes each after the 80-byte sample header: ADPCM coefficients
and start values). The mirror tracks and editor tracks that pick these songs use the same files, so they are fixed
too. Banks stay raw (the sound library reads them uncompressed).
"""
import struct

STREAMS = ('gcn/audio/stream08_dragonscastle.fsb', 'gcn/audio/stream09_dragonslair.fsb')
HEAD = 80                      # FSB3 sample header before the per-channel blocks
CHAN = 46                      # per-channel GameCube ADPCM block


def swapped(d):
    """The FSB3 stream with channels 0-1 and 2-3 traded (one sample, 4 channels)."""
    if d[:4] != b'FSB3':
        raise ValueError('not an FSB3 bank')
    n, shsize, dsize = struct.unpack_from('<3I', d, 4)
    chans = struct.unpack_from('<h', d, 24 + 62)[0]
    if n != 1 or chans != 4 or shsize != HEAD + 4 * CHAN or dsize % 8:
        raise ValueError('not a 4-channel stream (samples %d, channels %d, header %d)' % (n, chans, shsize))
    b = bytearray(d)
    h = 24 + HEAD
    b[h:h + 4 * CHAN] = d[h + 2 * CHAN:h + 4 * CHAN] + d[h:h + 2 * CHAN]
    a = 24 + shsize
    for k in range(4):                             # 8-byte groups c0 c0 c1 c1 c2 c2 c3 c3: the halves trade places
        b[a + k:a + dsize:8] = d[a + 4 + k:a + dsize:8]
        b[a + 4 + k:a + dsize:8] = d[a + k:a + dsize:8]
    return bytes(b)


def install(P, log=print):
    for path in STREAMS:
        if path not in P.files:
            continue
        d = P.get(path)
        if d[24 + 2:24 + 32].split(b'\0')[0].startswith(b'mus_ingame_'):    # (only the stock recordings)
            P.put(path, swapped(d), compress=False)
