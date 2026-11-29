#include "common.h"
#include "monitor.h"

void mon_init(monitor_t *m)
{
    sem_init(&m->mutex, 1, 1);
    sem_init(&m->next, 1, 0);
    m->next_count = 0;
}

void mon_destroy(monitor_t *m)
{
    sem_destroy(&m->mutex);
    sem_destroy(&m->next);
}

void mon_enter(monitor_t *m)
{
    P(&m->mutex);
}

void mon_leave(monitor_t *m)
{
    if (m->next_count > 0)
        V(&m->next);
    else
        V(&m->mutex);
}

void cond_init(cond_t *c)
{
    sem_init(&c->sem, 1, 0);
    c->count = 0;
}

void cond_destroy(cond_t *c)
{
    sem_destroy(&c->sem);
}

void cond_wait(monitor_t *m, cond_t *c)
{
    c->count++;
    if (m->next_count > 0)
        V(&m->next);
    else
        V(&m->mutex);
    P(&c->sem);
    c->count--;
}

void cond_signal(monitor_t *m, cond_t *c)
{
    if (c->count > 0) {
        m->next_count++;
        V(&c->sem);
        P(&m->next);
        m->next_count--;
    }
}
