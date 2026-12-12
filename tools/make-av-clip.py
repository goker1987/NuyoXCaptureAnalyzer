# Generate a 150-second calibration clip with matching source timeline.
import math, struct, wave, subprocess, pathlib
import imageio_ffmpeg
out=pathlib.Path("package")
out.mkdir(exist_ok=True)
wav=out/"av-tone.wav"
rate=48000
# 2 second period, 100ms 1kHz burst; start at exact sample zero each period.
tone=struct.pack("<"+"h"*4800,*[int(6000*math.sin(2*math.pi*1000*i/rate)) for i in range(4800)])
with wave.open(str(wav),"wb") as w:
    w.setnchannels(1);w.setsampwidth(2);w.setframerate(rate)
    for _ in range(75):w.writeframes(tone+b"\0"*(2*(rate*2-4800)))
subprocess.run([imageio_ffmpeg.get_ffmpeg_exe(),"-hide_banner","-loglevel","error","-y","-f","lavfi","-i","color=c=0x202020:s=640x360:r=60:d=150",
 "-i",str(wav),"-vf","drawbox=x=240:y=120:w=160:h=120:color=white:t=fill:enable='lt(mod(t,2),0.1)'",
 "-c:v","libx264","-preset","veryfast","-crf","18","-pix_fmt","yuv420p","-c:a","pcm_s16le","-shortest",str(out/"AV-calibration.mkv")],check=True)
wav.unlink()
