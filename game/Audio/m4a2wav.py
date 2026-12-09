import sys, av, numpy as np, wave
src, dst = sys.argv[1], sys.argv[2]
c = av.open(src); s = c.streams.audio[0]
print(src, s.codec_context.name, s.rate, s.channels if hasattr(s,'channels') else s.codec_context.channels, float(s.duration*s.time_base) if s.duration else None)
r = av.AudioResampler(format='s16', layout='stereo', rate=48000)
chunks=[]
for f in c.decode(s):
    for o in r.resample(f): chunks.append(o.to_ndarray().reshape(-1,2))
for o in r.resample(None): chunks.append(o.to_ndarray().reshape(-1,2))
a = np.concatenate(chunks)
amp = np.abs(a).max(axis=1)
nz = np.nonzero(amp > 64)[0]
print('samples', len(a), 'sec %.3f' % (len(a)/48000), 'first/last audible %.3f / %.3f s' % (nz[0]/48000, nz[-1]/48000), 'peak', amp.max())
print('rms head %.0f tail %.0f' % (np.sqrt((a[:4800].astype(float)**2).mean()), np.sqrt((a[-4800:].astype(float)**2).mean())))
start = max(0, nz[0] - 480)  # drop the encoder's leading silence (keep 10 ms) so the loop is tight
a = a[start:]
print('trimmed head %.3f s -> %.3f s' % (start/48000, len(a)/48000))
w = wave.open(dst,'wb'); w.setnchannels(2); w.setsampwidth(2); w.setframerate(48000); w.writeframes(a.tobytes()); w.close()
