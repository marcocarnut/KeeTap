/*
 * Between the core's USB device (usb.c) and the rest of the core (core.c).
 */
#ifndef USB_H
#define USB_H

#include <stdint.h>
#include "core.h"

extern uint8_t vnd[DM_VND_LEN];        /* the vendor report: core.c's */

void usb_init(void);                    /* the controller on, attached */
void usb_detach(void);                  /* off the bus, controller off */
void usb_poll(void);                    /* a control request, if one came */

/* core.c's, called from inside a SET_REPORT */
void core_vendor(void);                 /* vnd holds a request: answer it in vnd */
void core_awake(void);                  /* the lock lights were written */

#endif
