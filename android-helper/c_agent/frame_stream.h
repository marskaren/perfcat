#ifndef PERFCAT_FRAME_STREAM_H
#define PERFCAT_FRAME_STREAM_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Entry point for `perfcat-helper --frame-stream ...` (PFCS v2 dual-process engine).
 * argv[0] is the first argument AFTER `--frame-stream`.
 */
int pfcs_frame_stream_main(int argc, char** argv);

#ifdef __cplusplus
}
#endif

#endif
