// data_packet.h
#pragma pack(push, 1)  // verhindert Compiler-Padding!
struct SensorData {
    int8_t Id;
    int16_t vX;
    int16_t vY;
    int16_t vZ;
};
#pragma pack(pop)
