#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include "DRCMetadataInserter.h"
#include "bitstream.h"

namespace {
    const unsigned CORE_FRAME_LENGTH = 1024;
    const unsigned MAX_BYTES_PER_CHANNEL = 6144 / 8;

    const uint32_t ID_FIL = 6;
    const uint32_t ID_END = 7;
    const uint32_t EXT_DYNAMIC_RANGE = 11;

    /*
     * raw_data_block() is terminated by ID_END (all 1) and zero bits for
     * byte alignment, therefore the last 1 in the packet is the end of ID_END.
     * This way we can locate it without decoding the whole block.
     */
    size_t findEndElement(const uint8_t *data, size_t length)
    {
        if (length > 0 && data[length - 1]) {
            size_t end = length * 8;
            for (unsigned v = data[length - 1]; !(v & 1); v >>= 1)
                --end;
            if (end >= 3) {
                BitStream bs(data, length);
                bs.advance(end - 3);
                if (bs.get(3) == ID_END)
                    return end - 3;
            }
        }
        throw std::runtime_error("DRC metadata: ID_END not found in AAC packet");
    }
}

DRCMetadataInserter::DRCMetadataInserter(
        const std::shared_ptr<GainQueue> &gains, double makeup,
        unsigned frame_length, unsigned num_priming, unsigned nchannels)
    : m_gains(gains),
      m_makeup(makeup),
      m_frame_length(frame_length),
      m_max_packet_size(MAX_BYTES_PER_CHANNEL * nchannels)
{
    /*
     * MDCT window of the packet n is centered at (n + 1) * 1024 in the
     * decoder output, which is delayed by num_priming.
     * Take gains of one frame length around the center.
     * We use the minimum of them, since averaging lets short peaks through.
     */
    int64_t center = static_cast<int64_t>(CORE_FRAME_LENGTH) - num_priming;
    m_position = center * (frame_length / CORE_FRAME_LENGTH)
        - m_frame_length / 2;
}

const std::vector<uint8_t> &
DRCMetadataInserter::process(const void *data, size_t length)
{
    const uint8_t *bytes = static_cast<const uint8_t *>(data);
    double gain = m_makeup +
        m_gains->minimum(m_position, m_position + m_frame_length);
    m_position += m_frame_length;

    /* sign + magnitude, in 0.25dB unit */
    int ctl = static_cast<int>(std::floor(gain * 4.0 + 0.5));
    ctl = std::max(-127, std::min(127, ctl));

    BitStream bs(bytes, length);
    bs.advance(findEndElement(bytes, length));
    bs.put(ID_FIL, 3);
    bs.put(2, 4);                 /* count: size of the payload in bytes */
    bs.put(EXT_DYNAMIC_RANGE, 4);
    bs.put(0, 1);                 /* pce_tag_present */
    bs.put(0, 1);                 /* excluded_chns_present */
    bs.put(0, 1);                 /* drc_bands_present */
    bs.put(0, 1);                 /* prog_ref_level_present */
    bs.put(ctl < 0 ? 1 : 0, 1);   /* dyn_rng_sgn */
    bs.put(std::abs(ctl), 7);     /* dyn_rng_ctl */
    bs.put(ID_END, 3);
    bs.byteAlign();

    /*
     * When there's no room left, keep the packet as is.
     * Decoder is supposed to continue using the previous gain.
     */
    size_t size = bs.position() / 8;
    if (size > m_max_packet_size)
        m_packet.assign(bytes, bytes + length);
    else
        m_packet.assign(bs.data(), bs.data() + size);
    return m_packet;
}
