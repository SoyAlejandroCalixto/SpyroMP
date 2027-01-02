/* Spyro 2 multiplayer - the actors that several levels share, all together. */
#include "actors.h"

void actors_frame(const Frame* f) {
    jar_frame(f);
    balls_frame(f);
    shots_frame(f);
}

int actors_receive(const Packet* p) {
    return shots_on_receive(p) || balls_on_receive(p) || jar_on_receive(p) || cannon_on_receive(p);
}

void actors_tick(const Tick* t) {
    if (shots_active()) shots_tick(t->me, t->others, t->n_others);
    balls_tick(t->peers, t->n_peers);
    plants_tick(t->me, t->others, t->n_others);
    sharks_tick(t->n_others);
    jar_tick(t->peers, t->n_peers);
}
