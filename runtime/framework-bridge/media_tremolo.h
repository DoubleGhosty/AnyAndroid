#pragma once
// Tremolo's own functions, those C2SoftVorbisDec and OggExtractor call: for media_vorbis*.cpp only.
#include <cstdint>
#include <span>

extern "C" {
#include <codec_internal.h>
#include <ivorbiscodec.h>

int _vorbis_unpack_books(vorbis_info* vi, oggpack_buffer* opb);
int _vorbis_unpack_info(vorbis_info* vi, oggpack_buffer* opb);
long vorbis_packet_blocksize(vorbis_info* vi, ogg_packet* op);
}

namespace aa::bridge::media {

// A packet as Tremolo reads it: one buffer that is nobody's.
struct PacketReader {
  explicit PacketReader(std::span<const uint8_t> bytes) {
    buffer.data = const_cast<uint8_t*>(bytes.data());  // only read
    buffer.size = long(bytes.size());
    buffer.refcount = 1;
    reference.buffer = &buffer;
    reference.length = long(bytes.size());
    packet.packet = &reference;
    packet.bytes = reference.length;
  }
  PacketReader(const PacketReader&) = delete;
  PacketReader& operator=(const PacketReader&) = delete;

  ogg_buffer buffer{};
  ogg_reference reference{};
  ogg_packet packet{};
};

}  // namespace aa::bridge::media
