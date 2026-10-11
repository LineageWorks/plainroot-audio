#include "cava_analyzer.hpp"

#include <cava/cavacore.h>

#include <algorithm>
#include <cmath>

namespace plainroot::dsp {

CavaAnalyzer::CavaAnalyzer(std::size_t bars, unsigned int sample_rate,
                           int channels)
    : bars_(bars), sample_rate_(sample_rate), channels_(channels) {}

CavaAnalyzer::~CavaAnalyzer() {
  if (plan_ != nullptr) cava_destroy(plan_);
}

bool CavaAnalyzer::initialize(std::string* error) {
  const int nyquist = static_cast<int>(sample_rate_ / 2);
  if (bars_ == 0 || bars_ > 2048 || sample_rate_ == 0 ||
      autosens_ < 0 || autosens_ > 1 || !std::isfinite(noise_reduction_) ||
      noise_reduction_ < 0.0 || noise_reduction_ > 1.0 || low_cutoff_ < 1 ||
      high_cutoff_ <= low_cutoff_ || high_cutoff_ > nyquist ||
      (channels_ != 1 && channels_ != 2)) {
    if (error != nullptr) *error = "invalid Cava analyzer parameters";
    return false;
  }
  if (plan_ != nullptr) cava_destroy(plan_);
  plan_ = cava_init(static_cast<int>(bars_), sample_rate_, channels_, autosens_,
                    noise_reduction_, low_cutoff_, high_cutoff_);
  if (plan_ == nullptr) {
    if (error != nullptr) *error = "Cava initialization failed";
    return false;
  }
  input_.resize(max_samples_per_call * static_cast<std::size_t>(channels_));
  for (auto& output : output_) output.assign(bars_ * channels_, 0.0);
  published_.store(0, std::memory_order_release);
  return true;
}

bool CavaAnalyzer::configure(std::size_t bars, int autosens,
                             double noise_reduction, int low_cutoff,
                             int high_cutoff, std::string* error) {
  bars_ = bars;
  autosens_ = autosens;
  noise_reduction_ = noise_reduction;
  low_cutoff_ = low_cutoff;
  high_cutoff_ = high_cutoff;
  return initialize(error);
}

bool CavaAnalyzer::reconfigure(unsigned int sample_rate, int channels,
                               std::string* error) {
  sample_rate_ = sample_rate;
  channels_ = channels;
  return initialize(error);
}

void CavaAnalyzer::process(std::span<const float> interleaved_samples) {
  if (plan_ == nullptr || channels_ <= 0) return;
  const std::size_t channel_count = static_cast<std::size_t>(channels_);
  const std::size_t complete_samples =
      interleaved_samples.size() - (interleaved_samples.size() % channel_count);
  for (std::size_t offset = 0; offset < complete_samples;
       offset += max_samples_per_call * channel_count) {
    const std::size_t sample_count = std::min(
        max_samples_per_call, (complete_samples - offset) / channel_count);
    const std::size_t value_count = sample_count * channel_count;
    for (std::size_t i = 0; i < value_count; ++i)
      input_[i] = static_cast<double>(interleaved_samples[offset + i]) * 32767.0;
    const unsigned int current = published_.load(std::memory_order_relaxed);
    const unsigned int next = 1u - current;
    cava_execute(input_.data(), static_cast<int>(value_count),
                 output_[next].data(), plan_);
    published_.store(next, std::memory_order_release);
  }
}

std::vector<double> CavaAnalyzer::latest() const {
  std::vector<double> result(bars_ * static_cast<std::size_t>(channels_));
  copy_latest(result);
  return result;
}

void CavaAnalyzer::copy_latest(std::span<double> destination) const {
  const unsigned int current = published_.load(std::memory_order_acquire);
  const std::size_t count = std::min(destination.size(), output_[current].size());
  std::copy_n(output_[current].begin(), count, destination.begin());
}

}  // namespace plainroot::dsp
