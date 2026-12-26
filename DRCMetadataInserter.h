#ifndef DRC_METADATA_INSERTER_H
#define DRC_METADATA_INSERTER_H

#include <memory>
#include <vector>
#include <stdint.h>
#include "GainQueue.h"

/*
 * Inserts MPEG-4 dynamic_range_info() (ISO/IEC 14496-3) into AAC packets
 * coming out of the encoder. Coded audio is left untouched.
 */
class DRCMetadataInserter {
    std::shared_ptr<GainQueue> m_gains;
    double m_makeup;
    int64_t m_frame_length;
    int64_t m_position;  /* where the gain window of the next packet begins */
    size_t m_max_packet_size;
    std::vector<uint8_t> m_packet;
public:
    /*
     * frame_length: samples per packet (1024 for LC, 2048 for HE)
     * num_priming:  encoder delay, in samples of the AAC core
     */
    DRCMetadataInserter(const std::shared_ptr<GainQueue> &gains,
                        double makeup, unsigned frame_length,
                        unsigned num_priming, unsigned nchannels);

    /* Has to be called once for every packet, in order. */
    const std::vector<uint8_t> &process(const void *data, size_t length);
};

#endif
