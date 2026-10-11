#pragma once

#include <atomic>
#include <cstddef>
#include <span>
#include <string>
#include <vector>

struct cava_plan;

namespace plainroot::dsp {

class CavaAnalyzer final {
 public:
  // Keep analyzer resolution higher than any individual view. Views can
  // resample this spectrum to their own bar count without losing frequency
  // detail at the capture boundary.
  CavaAnalyzer(std::size_t bars = 2048, unsigned int sample_rate = 48000,
               int channels = 2);
  CavaAnalyzer(const CavaAnalyzer&) = delete;
  CavaAnalyzer& operator=(const CavaAnalyzer&) = delete;
  ~CavaAnalyzer();

  bool initialize(std::string* error);
  bool configure(std::size_t bars, int autosens, double noise_reduction,
                 int low_cutoff, int high_cutoff, std::string* error);
  bool reconfigure(unsigned int sample_rate, int channels, std::string* error);
  void process(std::span<const float> interleaved_samples);
  void copy_latest(std::span<double> destination) const;
  std::vector<double> latest() const;

  std::size_t bars() const { return bars_; }
  unsigned int sample_rate() const { return sample_rate_; }
  int channels() const { return channels_; }

 private:
  // Cava's temporal filters respond much more naturally to short updates.
  // This also matches the working legacy integration's processing granularity.
  static constexpr std::size_t max_samples_per_call = 4096;

  std::size_t bars_;
  unsigned int sample_rate_;
  int channels_;
  int autosens_ = 1;
  double noise_reduction_ = 0.35;
  int low_cutoff_ = 50;
  int high_cutoff_ = 10000;
  cava_plan* plan_ = nullptr;
  std::vector<double> input_;
  std::vector<double> output_[2];
  std::atomic<unsigned int> published_{0};
};

}  // namespace plainroot::dsp
