/* The step of a fixed-step frame, in 30 Hz frames, for a game's frame clock hook (a host override of the function that sets
 * the clock's step: games/standin/runtime/game_shim_eh.c). A cutscene's long sounds run on real time, but the timeline starts
 * them and its other sounds, so a scene that lags or rushes takes them along. On time the step is even, so jitter in the
 * measured length does not move the picture. *owed is how far the scene is behind real time: up to one even step stays owed,
 * past that an eighth of the rest goes each frame, at most 2.0 a frame, so a stall is paid without a burst and a machine
 * below the frame rate still keeps real time (down to 15 fps; slower, it lags by at most 90 frames).
 * *avg is a slow mean of the frame length (Witch Time #368): once it is clearly above even the frame rate is below the
 * scene's, so the step is the mean, up to what real time has run (owed + due), and the picture keeps within one even step of
 * the sound instead of 8 times the shortfall behind (133 ms at 30 fps in a 60 fps scene). A hitch moves the mean by 1/16 of
 * its excess, so for about 30 frames after it the debt is paid a little faster (1.22 times the even step at most after 3
 * even steps late, against 1.13). The mean is the machine's: the hook keeps it through loads and pauses and feeds it gameplay
 * frames too (scene_mean), so a scene starts at the frame rate the machine has been running instead of climbing to it.
 *
 * How a hook uses it, each frame: due = the measured frame / (1000 / 30) ms; even = 30 / the frame rate (1.0 at 30 fps). In a
 * fixed-step frame the clock's step is the game's own times scene_step(&owed, &avg, due, even); on a scene's first frame and
 * while its pause menu is open owed = 0, avg = max(avg, even) and the step is even. In any other frame scene_mean(&avg, due). */
#ifndef SCENE_STEP_H
#define SCENE_STEP_H
static inline void scene_mean(float *avg, float due) { *avg += ((due < 2.0f ? due : 2.0f) - *avg) / 16.0f; }
static inline float scene_step(float *owed, float *avg, float due, float even) {
    float base = even, run = *owed + due < *avg ? *owed + due : *avg;    /* the mean, but never past real time (a stale mean after slow frames) */
    if (*avg > even * 1.02f && run > even) base = run;
    float o = *owed + due - base, k = base;
    if (o > 90.0f) o = 90.0f;                      /* a window held for minutes must not fast-forward the scene for minutes */
    if (o < -90.0f) o = -90.0f;
    if (o > even) k += (o - even) / 8.0f; else if (o < -even) k += (o + even) / 8.0f;
    if (k < 0.005f) k = 0.005f;
    if (k > 2.0f) k = 2.0f;
    *owed = o + base - k;
    scene_mean(avg, due);
    return k;
}
/* A machine below about 30 fps takes the console's two logic steps a frame instead of one of twice the size (Witch Time
 * #421): at 22 fps the single step was 45 ms against the 16.7 ms the game's physics were made for (hats, rocks and cars
 * shook, dialogue trailed its sound), and two steps a frame are then at most 63 a second, about the console's 60. due is a
 * frame's length in 30 Hz frames. Eight slow frames in a row (31.7 ms and up) switch it on, so a hitch or a load on a fast
 * machine does not; two fast frames in a row switch it off, before two even steps a frame can run the scene more than a frame
 * ahead. While it returns 1 the hook must have the game run its logic step twice a frame, each with half of scene_step's step
 * (even = 1.0); never change it between the two kinds of a pair (scene_second), and count a scene's own frames only (a
 * loading screen's are long on any machine: *two = *run = 0 there). */
static inline int scene_two_steps(int *two, int *run, float due) {
    int slow = due >= 0.95f;
    if (slow == *two) *run = 0; else if (++*run >= (*two ? 2 : 8)) { *two = slow; *run = 0; }
    return *two;
}
/* A single step above 30 fps: the two kinds of fixed-step logic pass take turns (a hook of the game's logic pass).
 * half is whether the last frame ran the first kind alone; returns 1 when this frame should run the second kind. */
static inline int scene_second(int *half, int one) {
    int second = one && *half;
    *half = one && !*half;
    return second;
}
#endif
