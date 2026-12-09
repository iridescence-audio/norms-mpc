// cutd: crone/src/Commands.cpp without the MixerClient half; the queues are per instance (SoftcutClient::commands).
// The static members stay defined only because Commands.h declares them; cutd never posts to them.
#include <cstdio>
#include "Commands.h"
#include "SoftcutClient.h"
using namespace crone;
Commands Commands::mixerCommands;
Commands Commands::softcutCommands;
Commands::Commands() : q(COMMAND_Q_CAPACITY) {}
void Commands::post(Commands::Id id, float f) { CommandPacket p(id, -1, f); post(p); }
void Commands::post(Commands::Id id, int i, float f) { CommandPacket p(id, i, f); post(p); }
void Commands::post(Commands::Id id, int i, int j) { CommandPacket p(id, i, j); post(p); }
void Commands::post(Commands::Id id, int i, int j, float f) { CommandPacket p(id, i, j, f); post(p); }
void Commands::post(CommandPacket &p) {
    if (!q.try_enqueue(p)) std::fprintf(stderr, "cutd: command queue full, command dropped\n");
}
void Commands::handlePending(SoftcutClient *client) {
    CommandPacket p;
    while (q.try_dequeue(p)) client->handleCommand(&p);
}
