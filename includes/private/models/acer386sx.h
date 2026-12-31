#ifndef _ACER386SX_H_
#define _ACER386SX_H_

void acer386sx_init();
void acer386sx_set_oti067(void *oti067);
/*Turns the video chip on the board on or off.*/
void acer386sx_video_enable(int enable);

#endif /* _ACER386SX_H_ */
