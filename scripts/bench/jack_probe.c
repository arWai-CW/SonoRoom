#include <jack/jack.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static jack_port_t *tx, *rx;
static float *signal, *capture;
static size_t length, position;
static jack_client_t *client;
static struct cycle { size_t offset; jack_nframes_t frame; long long us; } cycles[10000];
static size_t cycle_count;
static jack_nframes_t xruns[10000];
static _Atomic size_t xrun_count;

static int xrun(void *arg)
{
    (void)arg;
    size_t i = atomic_fetch_add(&xrun_count, 1);
    if (i < sizeof(xruns) / sizeof(xruns[0]))
        xruns[i] = jack_frame_time(client);
    return 0;
}

static int process(jack_nframes_t n, void *arg)
{
    (void)arg;
    if (position < length && cycle_count < sizeof(cycles) / sizeof(cycles[0])) {
        struct timespec now;
        jack_nframes_t frame;
        jack_time_t start, end;
        float period;
        if (clock_gettime(CLOCK_MONOTONIC, &now) == 0 &&
            jack_get_cycle_times(client, &frame, &start, &end, &period) == 0)
            cycles[cycle_count++] = (struct cycle){position, frame,
                                                   (long long)now.tv_sec * 1000000 + now.tv_nsec / 1000};
    }
    float *out = jack_port_get_buffer(tx, n);
    const float *in = jack_port_get_buffer(rx, n);
    for (jack_nframes_t i = 0; i < n; ++i) {
        if (position < length) {
            out[i] = signal[position];
            capture[position++] = in[i];
        } else {
            out[i] = 0;
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 5 && argc != 6)
        return 2;
    FILE *input = fopen(argv[1], "rb");
    if (!input || fseek(input, 0, SEEK_END) != 0)
        return 2;
    long bytes = ftell(input);
    if (bytes <= 0 || bytes % sizeof(float) != 0 || fseek(input, 0, SEEK_SET) != 0)
        return 2;
    length = (size_t)bytes / sizeof(float);
    signal = malloc((size_t)bytes);
    capture = calloc(length, sizeof(float));
    if (!signal || !capture || fread(signal, sizeof(float), length, input) != length)
        return 2;
    fclose(input);

    client = jack_client_open("bench_probe", JackNoStartServer, NULL);
    if (!client || jack_get_sample_rate(client) != 48000 || jack_get_buffer_size(client) != 128)
        return 3;
    tx = jack_port_register(client, "tx", JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput, 0);
    rx = jack_port_register(client, "rx", JACK_DEFAULT_AUDIO_TYPE, JackPortIsInput, 0);
    if (!tx || !rx || jack_set_process_callback(client, process, NULL) != 0 ||
        jack_set_xrun_callback(client, xrun, NULL) != 0
        || jack_activate(client) != 0)
        return 3;
    if (jack_connect(client, jack_port_name(tx), argv[3])
        || (argc == 6 && jack_connect(client, jack_port_name(tx), argv[5]))
        || jack_connect(client, argv[4], jack_port_name(rx)))
        return 4;

    double seconds = (double)length / 48000 + 1;
    struct timespec duration = {(time_t)seconds, (long)((seconds - (time_t)seconds) * 1e9)};
    while (nanosleep(&duration, &duration) != 0) {}
    jack_client_close(client);
    FILE *output = fopen(argv[2], "wb");
    if (position != length || !output || fwrite(capture, sizeof(float), length, output) != length
        || fclose(output) != 0)
        return 5;
    char trace[4096];
    if (snprintf(trace, sizeof(trace), "%s.jack.csv", argv[2]) >= (int)sizeof(trace))
        return 6;
    FILE *meta = fopen(trace, "w");
    if (!meta)
        return 6;
    for (size_t i = 0; i < cycle_count; ++i)
        fprintf(meta, "cycle,%zu,%u,%lld\n", cycles[i].offset, cycles[i].frame, cycles[i].us);
    for (size_t i = 0; i < xrun_count && i < sizeof(xruns) / sizeof(xruns[0]); ++i)
        fprintf(meta, "xrun,%u\n", xruns[i]);
    if (fclose(meta) != 0)
        return 6;
    free(signal);
    free(capture);
    return 0;
}
