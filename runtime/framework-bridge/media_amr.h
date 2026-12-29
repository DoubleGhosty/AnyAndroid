#pragma once
// AMR, narrow band (audio/3gpp, 8000 Hz) and wide band (audio/amr-wb, 16000 Hz), on AOSP's own library
// (third_party/opencore-amr), as AOSP at android-17.0.0_r1 uses it:
//
// - the .amr and .awb files: AMRExtractor (media/module/extractors/amr/AMRExtractor.cpp);
// - c2.android.amrnb.decoder and c2.android.amrwb.decoder: C2SoftAmrDec
//   (media/codec2/components/amr_nb_wb/C2SoftAmrDec.cpp);
// - c2.android.amrnb.encoder: C2SoftAmrNbEnc (C2SoftAmrNbEnc.cpp there). The wide band encoder is another library
//   (VisualOn's), which is not here: c2.android.amrwb.encoder is neither listed nor made.
//
// A frame is 20 ms: a header byte (its type in bits 3 to 6), then as many bytes as the type says.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/media_encoder.h"
#include "framework-bridge/media_extractor.h"

namespace aa::bridge::media {

// getFrameSize of both: the size of a frame that starts with `header`, that byte included; 0 for a type that
// does not exist.
size_t amr_frame_size(bool wide, uint8_t header);

// AMRSource, but for where it stands (AmrCursor).
class AmrStream {
 public:
  enum class Status { kOk, kEndOfStream, kError };

  AmrCursor start() const { return AmrCursor{magic_size(), 0}; }
  // The frame at the cursor, which moves past it, or first where `seek_us` leads (negative: no seek).
  Status read(ByteSource& source, AmrCursor& cursor, int64_t seek_us, SeekMode mode, Sample& sample) const;

 private:
  friend bool open_amr(ByteSource& source, Container& out, std::string* error);

  uint64_t magic_size() const { return wide_ ? 9 : 6; }  // "#!AMR-WB\n", "#!AMR\n"

  bool wide_ = false;
  std::vector<uint64_t> offsets_;  // of every fiftieth frame (AOSP's table stops at 300, and it walks from there)
};

// SniffAMR.
bool is_amr(std::span<const uint8_t, 9> head);

// AMRExtractor's constructor. False with the reason (French) when it finds no track.
bool open_amr(ByteSource& source, Container& out, std::string* error);

// C2SoftAmrDec, for audio/3gpp or audio/amr-wb.
std::unique_ptr<Decoder> create_amr_decoder(const CodecConfig& config);

// C2SoftAmrNbEnc: 8000 Hz, one channel, a bitrate of AMR's eight (any other gives 7950). The frames an input
// completes come out together, at the time of the first one. nullptr with the reason in *error for another sound.
std::unique_ptr<Encoder> create_amr_encoder(const EncoderConfig& config, std::string* error);
const EncoderLimits& amr_encoder_limits();

}  // namespace aa::bridge::media
