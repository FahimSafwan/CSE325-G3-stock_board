#include "common.h"

void pb_start_read(board_t *b)
{
    mon_enter(&b->mon);
    if (b->m_writing || b->m_wait_writers > 0) {
        b->m_wait_readers++;
        cond_wait(&b->mon, &b->ok_to_read);
        b->m_wait_readers--;
    }
    b->m_readers++;
    cond_signal(&b->mon, &b->ok_to_read);
    mon_leave(&b->mon);
}

void pb_end_read(board_t *b)
{
    mon_enter(&b->mon);
    b->m_readers--;
    if (b->m_readers == 0)
        cond_signal(&b->mon, &b->ok_to_write);
    mon_leave(&b->mon);
}

void pb_start_write(board_t *b)
{
    mon_enter(&b->mon);
    if (b->m_writing || b->m_readers > 0) {
        b->m_wait_writers++;
        cond_wait(&b->mon, &b->ok_to_write);
        b->m_wait_writers--;
    }
    b->m_writing = 1;
    mon_leave(&b->mon);
}

void pb_end_write(board_t *b)
{
    mon_enter(&b->mon);
    b->m_writing = 0;
    if (b->m_wait_readers > 0)
        cond_signal(&b->mon, &b->ok_to_read);
    else
        cond_signal(&b->mon, &b->ok_to_write);
    mon_leave(&b->mon);
}
