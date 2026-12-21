#pragma once
// Shared audio/MIDI port constants and, on Unix, the small subset of the
// Linux JACK 1/2 C ABI used for runtime-only installations.
#include <cstdint>
#include <cstddef>
using Frames = uint32_t;
struct Client;
struct Port;
struct Event { Frames time; size_t size; unsigned char *buffer; };
constexpr unsigned Input=1, Output=2, Physical=4, NoStartServer=1;
constexpr char Audio[]="32 bit float mono audio", Midi[]="8 bit raw midi";
#ifndef _WIN32
extern "C" {
Client *jack_client_open(const char*,unsigned,unsigned*,...);
int jack_client_close(Client*);
int jack_activate(Client*);
int jack_deactivate(Client*);
void jack_on_shutdown(Client*,void(*)(void*),void*);
int jack_set_process_callback(Client*,int(*)(Frames,void*),void*);
int jack_set_sample_rate_callback(Client*,int(*)(Frames,void*),void*);
Frames jack_get_sample_rate(Client*);
Frames jack_get_buffer_size(Client*);
Port *jack_port_register(Client*,const char*,const char*,unsigned long,unsigned long);
const char *jack_port_name(const Port*);
int jack_port_is_mine(const Client*,const Port*);
Port *jack_port_by_name(Client*,const char*);
const char **jack_get_ports(Client*,const char*,const char*,unsigned long);
void jack_free(void*);
int jack_port_connected_to(const Port*,const char*);
int jack_connect(Client*,const char*,const char*);
void *jack_port_get_buffer(Port*,Frames);
uint32_t jack_midi_get_event_count(void*);
int jack_midi_event_get(Event*,void*,uint32_t);
}
#endif
