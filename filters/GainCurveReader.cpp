#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include "GainCurveReader.h"
#include "platformutil.h"
#include "strutil.h"

namespace {
    const char *skip_space(const char *s)
    {
        while (*s == ' ' || *s == '\t')
            ++s;
        return s;
    }

    /* Parses a number followed by delim, and moves *s after it. */
    bool parse_column(const char **s, char delim, double *value)
    {
        char *end;
        *value = std::strtod(*s, &end);
        if (end == *s || !std::isfinite(*value))
            return false;
        const char *p = skip_space(end);
        if (*p != delim)
            return false;
        *s = delim ? p + 1 : p;
        return true;
    }

    std::string load_file(const std::string &path)
    {
        std::shared_ptr<FILE> fp(platform::fopen(path, "rb"), std::fclose);
        std::string text;
        std::vector<char> buf(0x10000);
        size_t n;
        while ((n = std::fread(buf.data(), 1, buf.size(), fp.get())) > 0)
            text.append(buf.data(), n);
        if (std::ferror(fp.get()))
            throw std::runtime_error(path + ": read error");
        return text;
    }
}

std::shared_ptr<GainCurve> loadGainCurve(const std::string &path)
{
    const std::string text = load_file(path);
    auto curve = std::make_shared<GainCurve>();
    size_t pos = text.compare(0, 3, "\xef\xbb\xbf") ? 0 : 3; /* BOM */
    bool first = true;

    for (unsigned lineno = 1; pos < text.size(); ++lineno) {
        size_t eol = std::min(text.find('\n', pos), text.size());
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();

        const char *s = skip_space(line.c_str());
        if (!*s)
            continue;
        bool maybe_header = first && !std::strchr("+-.0123456789", *s);
        first = false;
        if (maybe_header)
            continue;

        double time, gain;
        if (!parse_column(&s, ',', &time) || !parse_column(&s, '\0', &gain))
            throw std::runtime_error(strutil::format(
                "%s: line %u: has to be <time>,<gain>", path.c_str(), lineno));
        if (!curve->empty() && time < curve->back().first)
            throw std::runtime_error(strutil::format(
                "%s: line %u: time is going backward", path.c_str(), lineno));
        curve->push_back(std::make_pair(time, static_cast<float>(gain)));
    }
    if (curve->empty())
        throw std::runtime_error(path + ": no gain found");
    return curve;
}

size_t GainCurveReader::readSamples(void *buffer, size_t nsamples)
{
    nsamples = source()->readSamples(buffer, nsamples);
    if (m_gainbuf.size() < nsamples)
        m_gainbuf.resize(nsamples);

    const double rate = getSampleFormat().mSampleRate;
    for (size_t i = 0; i < nsamples; ) {
        /* Time is rounded to the nearest sample. */
        double now = m_position + static_cast<double>(i) + 0.5;
        double next = 0.0;
        while (m_next < m_curve->size()) {
            next = ((*m_curve)[m_next].first - m_origin) * rate;
            if (next >= now)
                break;
            m_gain = (*m_curve)[m_next++].second;
        }
        size_t end = nsamples;
        if (m_next < m_curve->size() && next - now < nsamples - i)
            end = std::min(nsamples,
                           i + 1 + static_cast<size_t>(next - now));
        std::fill(m_gainbuf.begin() + i, m_gainbuf.begin() + end, m_gain);
        i = end;
    }
    m_gain_queue->push(m_gainbuf.data(), nsamples);
    m_position += nsamples;
    return nsamples;
}
