#include <jack/jack.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static jack_port_t *tx, *rx;
static float *signal, *capture;
static size_t length, position;

static int process(jack_nframes_t n, void *arg)
{
    (void)arg;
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

    jack_client_t *client = jack_client_open("bench_probe", JackNoStartServer, NULL);
    if (!client || jack_get_sample_rate(client) != 48000 || jack_get_buffer_size(client) != 128)
        return 3;
    tx = jack_port_register(client, "tx", JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput, 0);
    rx = jack_port_register(client, "rx", JACK_DEFAULT_AUDIO_TYPE, JackPortIsInput, 0);
    if (!tx || !rx || jack_set_process_callback(client, process, NULL) != 0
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
    free(signal);
    free(capture);
    return 0;
}
