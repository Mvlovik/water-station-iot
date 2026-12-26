#pragma once
extern "C" void receive_on_stm(uint8_t);
struct SoftwareSerial {
    SoftwareSerial(int, int) {}
    void begin(int) {}
    void listen() {}
    int available() { return 0; }
    int read() { return -1; }
    void flush() {}
    void write(const uint8_t *buf, int n) {
        while (n--) receive_on_stm(*buf++);
    }
};
