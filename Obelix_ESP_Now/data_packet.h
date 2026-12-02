// data_packet.h
#pragma pack(push, 1)  // verhindert Compiler-Padding!
struct SensorData {
    int16_t x;
    int16_t y;
    int16_t f;
};
#pragma pack(pop)
