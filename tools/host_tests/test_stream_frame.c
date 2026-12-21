#include <stdint.h>
#include <stdio.h>
#include "stream_encode_frame.inc"
int main(void)
{
    /* seq 200, ax=-1000 ay=17 az=1063 gx=-32768 gy=32767 gz=-1 */
    const int16_t v[6] = { -1000, 17, 1063, -32768, 32767, -1 };
    uint8_t payload[13], frame[20];
    payload[0] = 200;
    for (int i = 0; i < 6; i++) { payload[1 + 2 * i] = (uint8_t)((uint16_t)v[i] & 0xFF); payload[2 + 2 * i] = (uint8_t)((uint16_t)v[i] >> 8); }
    stream_encode_frame('#', payload, frame);
    fwrite(frame, 1, 20, stdout);
    return 0;
}
