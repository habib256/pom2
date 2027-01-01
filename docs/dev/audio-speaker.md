# Speaker (`$C030`)

How the 1-bit speaker's toggles become samples, and what its amplifier does to them.

Files: `src/SpeakerDevice.{h,cpp}`

- `SpeakerDevice` is an `AudioSource` based on MAME's oversampled speaker (`spkrdev.cpp:74-398 @ mame0289`).
- **CPU side**: each `$C030-$C03F` toggle goes into a 16 K ring with a sub-instruction stamp, `cycleCounter + cpu->getCurrentInstructionCycles()`.
- **Audio thread**: 4× oversample, each sub-sample the rectangle-integrated level over its complete fractional CPU-cycle window → 64-tap **Blackman**-windowed sinc (cutoff sr/4), normalised by the kernel's signed sum (unity passband gain) → DC blocker. Its pole is 0.995 at 44.1 kHz and follows the rate (`pow(0.995, 44100/sr)`), so the bass is the same at 44.1, 48 and 96 kHz. Its state is flushed to 0 below 1e-30 ([why](audio-device.md#contract)).
- **The level is not held for ever on a II, II+ or //e.** One Darlington behind 0.1 uF and 47K (51K on Apple's //e drawing) drives the speaker, holds about 30000 cycles after a rising edge, then lets go over about 70000, so isolated accesses click one time in two. The //c's push-pull driver holds both levels and clicks at every access ([B]). [A] / [B] sources and the [F] on a short low half: `SpeakerDevice.h`, `kHoldCycles`.
- **Catch-up** when the producer runs too far ahead: past 2 × the lead (0.10 s by default) without a real-time host; past lead + max(lead, 0.25 s) once the desktop has set one (`setRealtimeLead`). The cursor then snaps to one lead behind the newest toggle. How the desktop manages the lead, and the counters that prove no toggle is lost: [audio-device.md](audio-device.md#the-speakers-lead).

Pinned by `speaker_audio_quality`: ultrasonic rejection, bass consistency, callback-size independence, flush to zero.
