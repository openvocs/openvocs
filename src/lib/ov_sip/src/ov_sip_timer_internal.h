/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)
        Copyright (c) 2026 Spacecomms GmbH

        Licensed under the Apache License, Version 2.0 (the "License");
        you may not use this file except in compliance with the License.
        You may obtain a copy of the License at

                http://www.apache.org/licenses/LICENSE-2.0

        Unless required by applicable law or agreed to in writing, software
        distributed under the License is distributed on an "AS IS" BASIS,
        WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
        See the License for the specific language governing permissions and
        limitations under the License.

        This file is part of the openvocs project. https://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_sip_timer_internal.h
        @author         Markus Töpfer

        @date           2026-12-22

        A timer of the event loop which is there when it is needed.

        The loop may have none left (config.max.timers), or no descriptor
        for one, when it is asked. Whoever has nothing else to wake it up
        waits forever then. So each part of the library holds a spare
        timer from the start: it is given back for the one which is
        needed, and taken again as soon as there is one. The spare timer
        expires now and then, and wakes its owner for what is still missing.

        In the thread of the event loop only. Not installed.

        ------------------------------------------------------------------------
*/
#ifndef ov_sip_timer_internal_h
#define ov_sip_timer_internal_h

#include <ov_net/ov_event_loop.h>

#define OV_SIP_TIMER_SPARE_USEC (60ULL * 1000 * 1000)

typedef struct {

    ov_event_loop *loop;
    uint32_t spare;

    void *owner;
    void (*wake)(void *owner);

} ov_sip_timer;

/*----------------------------------------------------------------------------*/

static bool ov_sip_timer_expired(uint32_t id, void *data);

/* Take the spare timer again */
static inline void ov_sip_timer_restore(ov_sip_timer *self) {

    if (OV_TIMER_INVALID == self->spare)
        self->spare = ov_event_loop_timer_set(
            self->loop, OV_SIP_TIMER_SPARE_USEC, self, ov_sip_timer_expired);
}

/*----------------------------------------------------------------------------*/

static bool ov_sip_timer_expired(uint32_t id, void *data) {

    (void)id;

    ov_sip_timer *self = data;

    self->spare = OV_TIMER_INVALID;
    ov_sip_timer_restore(self);

    // (self may be gone after it)
    self->wake(self->owner);
    return true;
}

/*----------------------------------------------------------------------------*/

static inline void ov_sip_timer_init(ov_sip_timer *self, ov_event_loop *loop,
                                     void *owner, void (*wake)(void *owner)) {

    *self = (ov_sip_timer){.loop = loop,
                           .spare = OV_TIMER_INVALID,
                           .owner = owner,
                           .wake = wake};
    ov_sip_timer_restore(self);
}

/*----------------------------------------------------------------------------*/

static inline void ov_sip_timer_clear(ov_sip_timer *self) {

    if (self->loop && (OV_TIMER_INVALID != self->spare))
        ov_event_loop_timer_unset(self->loop, self->spare, NULL);

    self->spare = OV_TIMER_INVALID;
}

/*----------------------------------------------------------------------------*/

/* As ov_event_loop_timer_set, with the spare timer if there is no other */
static inline uint32_t ov_sip_timer_set(ov_sip_timer *self, uint64_t usec,
                                        void *data,
                                        bool (*callback)(uint32_t id,
                                                         void *data)) {

    uint32_t id = ov_event_loop_timer_set(self->loop, usec, data, callback);

    if ((OV_TIMER_INVALID != id) || (OV_TIMER_INVALID == self->spare))
        return id;

    ov_sip_timer_clear(self);
    return ov_event_loop_timer_set(self->loop, usec, data, callback);
}

#endif /* ov_sip_timer_internal_h */
