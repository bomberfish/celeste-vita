#ifndef CV_AUDIO_PATHS_H
#define CV_AUDIO_PATHS_H

#ifdef CV_VENEZIA_TEST_APP
#define CV_AUDIO_LOG_PATH "ux0:data/Celeste/venezia-probe/game-codec.log"
#define CV_AUDIO_WORKER_LOG_PATH "ux0:data/Celeste/venezia-probe/game-reserve.log"
#define CV_AUDIO_TEST_BANK_ROOT "ux0:data/Celeste/venezia-probe/virtual/original-banks/"
#else
#define CV_AUDIO_LOG_PATH "ux0:data/Celeste/audio.log"
#define CV_AUDIO_WORKER_LOG_PATH "ux0:data/Celeste/audio-worker.log"
#endif

#endif
