#ifndef CSI2SIM_RNG_HPP
#define CSI2SIM_RNG_HPP

#include <cstdint>

namespace csi2sim {

/// xoshiro256** seeded through splitmix64. Small, fast, deterministic across
/// platforms.
class Rng {
public:
  explicit Rng(uint64_t seed = 1) { reseed(seed); }

  void reseed(uint64_t seed) {
    for (auto &w : m_state) {
      seed += 0x9E3779B97F4A7C15ull;
      uint64_t z = seed;
      z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
      z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
      w = z ^ (z >> 31);
    }
  }

  uint64_t next() {
    const uint64_t result = rotl(m_state[1] * 5, 7) * 9;
    const uint64_t t = m_state[1] << 17;
    m_state[2] ^= m_state[0];
    m_state[3] ^= m_state[1];
    m_state[1] ^= m_state[2];
    m_state[0] ^= m_state[3];
    m_state[2] ^= t;
    m_state[3] = rotl(m_state[3], 45);
    return result;
  }

private:
  static uint64_t rotl(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }
  uint64_t m_state[4];
};

/// Precomputed Bernoulli(p) test: one RNG draw and one compare per call.
class Bernoulli {
public:
  explicit Bernoulli(double p = 1.0) {
    if (p >= 1.0) {
      m_always = true;
    } else if (p <= 0.0) {
      m_threshold = 0;
    } else {
      m_threshold = static_cast<uint64_t>(p * 18446744073709551616.0);
    }
  }
  bool operator()(Rng &rng) const {
    return m_always || rng.next() < m_threshold;
  }
  bool always() const { return m_always; }

private:
  bool m_always = false;
  uint64_t m_threshold = 0;
};

} // namespace csi2sim

#endif // CSI2SIM_RNG_HPP
