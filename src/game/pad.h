/* Controller (pad.c) for the look and walk code (look.c) */
#pragma once
void pad_look(double *yaw, double *pitch);        /* engine angles per second, pitch + = down */
void pad_stick_look(double *x, double *y);        /* the look stick after dead zone and curve, -1..1, y + = down */
int pad_move(double *x, double *y);               /* 1 = the walk stick is pushed: x + right, y + forward */
int pad_buttons(void);                            /* mouse buttons the controller holds (1 left, 2 right) */
void pad_poll(void);                              /* once per input_pump */
