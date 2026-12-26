#ifndef GAIN_CURVE_READER_H
#define GAIN_CURVE_READER_H

#include <string>
#include <utility>
#include <vector>
#include "FilterBase.h"
#include "GainQueue.h"

/*
 * Gain given as a function of time.
 * Each point is a pair of time (in seconds) and gain (in dB), and is effective
 * until the next one. Gain is 0dB before the first point.
 * No assumption is made on the interval of points.
 */
typedef std::vector<std::pair<double, float>> GainCurve;

/*
 * Loads CSV having 2 columns (time and gain). Header line is optional.
 */
std::shared_ptr<GainCurve> loadGainCurve(const std::string &path);

/*
 * Passes samples through as is, and pushes gains (in dB) to the queue.
 */
class GainCurveReader: public FilterBase {
    std::shared_ptr<GainCurve> m_curve;
    std::shared_ptr<GainQueue> m_gain_queue;
    std::vector<float> m_gainbuf;
    double m_origin;
    int64_t m_position;
    size_t m_next;     /* index of the next point in the curve */
    float m_gain;
public:
    /*
     * origin: time (in seconds) on the curve where src begins
     */
    GainCurveReader(const std::shared_ptr<ISource> &src,
                    const std::shared_ptr<GainCurve> &curve, double origin)
        : FilterBase(src),
          m_curve(curve),
          m_gain_queue(std::make_shared<GainQueue>()),
          m_origin(origin),
          m_position(0),
          m_next(0),
          m_gain(0.0f)
    {}
    const std::shared_ptr<GainQueue> &gainQueue() const
    {
        return m_gain_queue;
    }
    size_t readSamples(void *buffer, size_t nsamples);
};

#endif
