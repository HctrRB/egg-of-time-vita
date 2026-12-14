/* Native Nintendo DS cutscene playback state and Extras Theater skip hook (movie_theater.c). */
#pragma once

/* Any thread: 1 while a DS cutscene is running. */
int movie_running(void);
/* Resets playback state on state load or reboot. */
void movie_reset(void);
/* Game thread: records held input when a cutscene starts so a pre-held button does not skip immediately. */
void movie_theater_start(void);
