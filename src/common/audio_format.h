/* Setup publishes this only after every asset has been verified and synced. */
#ifndef CV_AUDIO_FORMAT_H
#define CV_AUDIO_FORMAT_H

#define CV_SETUP_CONVERTED "CVSETUP1\n"
#define CV_SETUP_ORIGINAL "CVVNZ001\n"
#define CV_SETUP_STAMP_BYTES 9

#ifdef CV_VENEZIA_AUDIO
#define CV_SETUP_CURRENT CV_SETUP_ORIGINAL
#else
#define CV_SETUP_CURRENT CV_SETUP_CONVERTED
#endif

#endif
