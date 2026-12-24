/* Whole clock steps for real-time cutscenes at 60 fps (from Moon River #112), for a game's cutscene clock hook: the
 * alternative to scene_step.h for a game whose cutscenes keep more than one time.
 *
 * With cutscene_fps = 60 a clock that follows real time steps 0.83 or 1.49 now and then. In Bayonetta 2 the cutscene player
 * keeps one time per shot and the cutscene's events keep another; on the console both only ever see the fixed step 2.0. With
 * fractions they came apart by a frame: a picture inside the frame froze one frame after the cut to the next shot instead of
 * before it, and that shot's first frame stood there turned until the frame swung away.
 *
 * So the step the game sees is 1 or 2 (in 60 Hz frames), and what real time is owed is carried (*acc, in steps): over a
 * cutscene the sum is real time within two steps, which keeps picture and sound together. A hook calls it on the measured
 * step only while a cutscene runs at cutscene_fps = 60, and sets *acc = 0 when one starts.
 * shortcut: a clock that runs fast for long is not followed (the debt stops at one step: there is no step 0 to pay it
 * with); the frame limiter keeps 60, so that is jitter only. Upgrade if a step of 0 proves safe. */
#ifndef STEP_WHOLE_H
#define STEP_WHOLE_H
static inline float step_whole(float *acc, float step) {
    if (!(step > 0.0f)) return step;               /* a stopped clock (or NaN) stays as it is */
    float t = *acc + step, out = t >= 2.0f ? 2.0f : 1.0f;
    *acc = t - out < -1.0f ? -1.0f : t - out;
    return out;
}
#endif
