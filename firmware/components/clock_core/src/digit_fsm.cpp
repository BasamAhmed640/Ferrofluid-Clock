#include "clock_core/digit_fsm.hpp"
#include "clock_core/pwm_composer.hpp"

namespace ferro {

namespace {
// Top-down release/drain tiers (crown -> bottom pool)
constexpr std::array<uint8_t, 5> kDrainTiers = {
    seg::A,
    static_cast<uint8_t>(seg::B | seg::F),
    seg::G,
    static_cast<uint8_t>(seg::C | seg::E),
    seg::D,
};

// Bottom-up lift & cascade tiers (bottom pool -> crown)
constexpr std::array<uint8_t, 5> kCascadeTiers = {
    seg::D,
    static_cast<uint8_t>(seg::C | seg::E),
    seg::G,
    static_cast<uint8_t>(seg::B | seg::F),
    seg::A,
};

// 12-hour HourTens physically populates only 3 coils (Lift, C, B):
// dedicated 2-tier sequences guarantee continuous liquid tether with zero dead gaps.
constexpr std::array<uint8_t, 2> kDrainTiers12hH10   = {seg::B, seg::C};
constexpr std::array<uint8_t, 2> kCascadeTiers12hH10 = {seg::C, seg::B};
}  // namespace

DigitChoreographyFsm::DigitChoreographyFsm(const ClockConfig& cfg) noexcept
    : cfg_(cfg) {
    cfg_.sanitize();
    // Initialize boot state with all coils OFF until a target time is commanded
    current_.value = {DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK};
    target_.value  = {DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK};
    duties_.fill(0u);
}

void DigitChoreographyFsm::set_config(const ClockConfig& cfg) noexcept {
    cfg_ = cfg;
    cfg_.sanitize();
    compute_duties();
}

void DigitChoreographyFsm::set_target_digits(const DisplayDigits& target) noexcept {
    target_ = target;
    if (mode_ == OperatingMode::ManualBench) {
        return;  // Remember target for when normal clock resumes
    }
    for (uint8_t d = 0; d < hw::NUM_DIGITS; ++d) {
        if (static_cast<int8_t>(d) == active_digit_) {
            // The active digit finishes forming transition_value_ first (never abort mid-cascade, the fluid
            // would be stranded). finish_active_transition() re-queues it if the target moved meanwhile.
            continue;
        }
        // Re-evaluate (not just set) so a target that reverts to the displayed value cancels a pending redraw.
        // During a PoolSweep every digit stays queued for its rebalance pass.
        if (mode_ != OperatingMode::PoolSweep) {
            dirty_[d] = (target_.value[d] != current_.value[d]);
        } else if (target_.value[d] != current_.value[d]) {
            dirty_[d] = true;
        }
    }
    if (active_digit_ < 0) {
        start_next_pending_digit();
    }
    compute_duties();
}

void DigitChoreographyFsm::leave_manual_bench_state() noexcept {
    // After bench tests the fluid distribution is unknown: assume everything is in the pool and re-form.
    current_.value = {DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK};
    manual_duties_.fill(0u);
}

void DigitChoreographyFsm::trigger_pool_sweep() noexcept {
    if (mode_ == OperatingMode::ManualBench) {
        leave_manual_bench_state();
    }
    mode_ = OperatingMode::PoolSweep;
    // Mark all 4 digits dirty so each performs full top-down drain + bottom-up lift rebalance
    for (uint8_t d = 0; d < hw::NUM_DIGITS; ++d) {
        dirty_[d] = true;
    }
    active_digit_ = -1;
    stage_        = DigitStage::IdleHold;
    stage_ms_     = 0;
    start_next_pending_digit();
    compute_duties();
}

void DigitChoreographyFsm::set_manual_bench(const DutyArray& duties) noexcept {
    mode_         = OperatingMode::ManualBench;
    active_digit_ = -1;
    stage_        = DigitStage::IdleHold;
    stage_ms_     = 0;
    for (uint8_t ch = 0; ch < hw::TOTAL_CHANNELS; ++ch) {
        manual_duties_[ch] = ClockConfig::quantize_duty(duties[ch], cfg_.max_duty_pct);
    }
    compute_duties();
}

void DigitChoreographyFsm::resume_normal_clock() noexcept {
    mode_         = OperatingMode::NormalClock;
    active_digit_ = -1;
    stage_        = DigitStage::IdleHold;
    stage_ms_     = 0;
    // Re-form target digits cleanly from pool after bench tests
    leave_manual_bench_state();
    for (uint8_t d = 0; d < hw::NUM_DIGITS; ++d) {
        dirty_[d] = (target_.value[d] != DIGIT_BLANK);
    }
    start_next_pending_digit();
    compute_duties();
}

void DigitChoreographyFsm::force_all_off() noexcept {
    active_digit_ = -1;
    stage_        = DigitStage::IdleHold;
    stage_ms_     = 0;
    dirty_.fill(false);
    current_.value = {DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK, DIGIT_BLANK};
    manual_duties_.fill(0u);
    duties_.fill(0u);
}

void DigitChoreographyFsm::set_outputs_enabled(bool enabled) noexcept {
    const bool restored = enabled && !outputs_enabled_;
    outputs_enabled_ = enabled;
    if (restored && mode_ != OperatingMode::ManualBench) {
        // Holding duty cannot lift fluid back out of the pool: drain whatever is left top-down and
        // re-lift every digit, exactly like the nightly rebalance.
        trigger_pool_sweep();
    }
}

uint8_t DigitChoreographyFsm::target_mask_for_digit(uint8_t d, uint8_t digit_val) const noexcept {
    uint8_t mask = digit_to_segment_mask(digit_val);
    // In 12-hour mode, Hour Tens physically populates only Seg B & C (+ Lift)
    if (!cfg_.use_24h && d == static_cast<uint8_t>(DigitId::HourTens)) {
        mask = static_cast<uint8_t>(mask & (seg::B | seg::C));
    }
    return mask;
}

void DigitChoreographyFsm::start_next_pending_digit() noexcept {
    // Pass 1-digit peak token sequentially: H10 -> H1 -> M10 -> M1
    for (uint8_t d = 0; d < hw::NUM_DIGITS; ++d) {
        if (dirty_[d]) {
            begin_digit_transition(d);
            return;
        }
    }
    // All digits settled
    active_digit_ = -1;
    stage_        = DigitStage::IdleHold;
    stage_ms_     = 0;
    if (mode_ == OperatingMode::PoolSweep) {
        mode_ = OperatingMode::NormalClock;
    }
}

void DigitChoreographyFsm::begin_digit_transition(uint8_t d) noexcept {
    dirty_[d]         = false;
    active_digit_     = static_cast<int8_t>(d);
    stage_ms_         = 0;
    transition_value_ = target_.value[d];
    from_mask_        = target_mask_for_digit(d, current_.value[d]);
    to_mask_          = target_mask_for_digit(d, transition_value_);

    if (from_mask_ != 0u) {
        stage_ = DigitStage::ReleaseDrain;
    } else if (to_mask_ != 0u) {
        stage_ = DigitStage::LiftCascade;
    } else {
        // Blank -> Blank: nothing to actuate
        finish_active_transition(d);
    }
}

void DigitChoreographyFsm::finish_active_transition(uint8_t d) noexcept {
    // Commit what was PHYSICALLY formed (transition_value_), not whatever target_ says now.
    current_.value[d] = transition_value_;
    ++transitions_completed_;
    if (target_.value[d] != current_.value[d]) {
        dirty_[d] = true;  // Target moved while this digit was mid-cascade -> queue a follow-up redraw
    }
    start_next_pending_digit();
}

void DigitChoreographyFsm::tick_ms(uint32_t dt_ms) noexcept {
    if (mode_ == OperatingMode::ManualBench) {
        compute_duties();
        return;
    }

    if (active_digit_ < 0) {
        start_next_pending_digit();
    }

    uint32_t rem_ms = dt_ms;
    while (rem_ms > 0u && active_digit_ >= 0) {
        const uint8_t d = static_cast<uint8_t>(active_digit_);
        const bool h10_12h = (!cfg_.use_24h && d == static_cast<uint8_t>(DigitId::HourTens));

        uint32_t stage_dur = 0u;
        if (stage_ == DigitStage::ReleaseDrain) {
            const uint8_t tier_cnt = h10_12h ? static_cast<uint8_t>(kDrainTiers12hH10.size())
                                             : static_cast<uint8_t>(kDrainTiers.size());
            stage_dur = static_cast<uint32_t>(tier_cnt) * cfg_.drain_step_ms;
        } else if (stage_ == DigitStage::LiftCascade) {
            const uint8_t* tiers    = h10_12h ? kCascadeTiers12hH10.data() : kCascadeTiers.data();
            const uint8_t  tier_cnt = h10_12h ? static_cast<uint8_t>(kCascadeTiers12hH10.size())
                                              : static_cast<uint8_t>(kCascadeTiers.size());
            uint8_t top_tier = 0;
            for (uint8_t t = 0; t < tier_cnt; ++t) {
                if ((to_mask_ & tiers[t]) != 0u) {
                    top_tier = t;
                }
            }
            stage_dur = cfg_.lift_pulse_ms + static_cast<uint32_t>(top_tier + 1u) * cfg_.cascade_overlap_ms;
        } else if (stage_ == DigitStage::SnapHold) {
            stage_dur = cfg_.snap_ms;
        } else {
            break;
        }

        const uint32_t need = (stage_ms_ < stage_dur) ? (stage_dur - stage_ms_) : 0u;
        if (rem_ms < need) {
            stage_ms_ += rem_ms;
            rem_ms = 0u;
            break;
        }

        rem_ms -= need;
        if (stage_ == DigitStage::ReleaseDrain) {
            if (to_mask_ != 0u) {
                stage_    = DigitStage::LiftCascade;
                stage_ms_ = 0u;
            } else {
                finish_active_transition(d);
            }
        } else if (stage_ == DigitStage::LiftCascade) {
            stage_    = DigitStage::SnapHold;
            stage_ms_ = 0u;
        } else if (stage_ == DigitStage::SnapHold) {
            finish_active_transition(d);
        }
    }

    compute_duties();
}

void DigitChoreographyFsm::apply_digit_hold(uint8_t d, uint8_t digit_val) noexcept {
    const uint8_t mask = target_mask_for_digit(d, digit_val);
    const uint8_t base = static_cast<uint8_t>(d * hw::CHANNELS_PER_DIGIT);
    for (uint8_t bit = 0; bit < 7u; ++bit) {
        const uint8_t ch = static_cast<uint8_t>(base + bit);
        duties_[ch] = ((mask & (1u << bit)) != 0u) ? cfg_.effective_hold(ch) : 0u;
    }
    duties_[base + 7u] = 0u;  // Lift/Park OFF during steady hold
}

void DigitChoreographyFsm::apply_transition_digit(uint8_t d) noexcept {
    const uint8_t base = static_cast<uint8_t>(d * hw::CHANNELS_PER_DIGIT);
    for (uint8_t bit = 0; bit < hw::CHANNELS_PER_DIGIT; ++bit) {
        duties_[base + bit] = 0u;
    }

    const bool h10_12h = (!cfg_.use_24h && d == static_cast<uint8_t>(DigitId::HourTens));

    if (stage_ == DigitStage::ReleaseDrain) {
        const uint8_t* tiers    = h10_12h ? kDrainTiers12hH10.data() : kDrainTiers.data();
        const uint8_t  tier_cnt = h10_12h ? static_cast<uint8_t>(kDrainTiers12hH10.size())
                                          : static_cast<uint8_t>(kDrainTiers.size());
        // Drop tiers strictly top-down: crown drops first, bottom pool tier drops last
        const uint32_t dropped_idx = stage_ms_ / cfg_.drain_step_ms;
        uint8_t remaining_mask = 0u;
        for (uint8_t t = 0; t < tier_cnt; ++t) {
            if (t > dropped_idx) {
                remaining_mask = static_cast<uint8_t>(remaining_mask | (from_mask_ & tiers[t]));
            }
        }
        for (uint8_t bit = 0; bit < 7u; ++bit) {
            const uint8_t ch = static_cast<uint8_t>(base + bit);
            duties_[ch] = ((remaining_mask & (1u << bit)) != 0u) ? cfg_.effective_hold(ch) : 0u;
        }
        duties_[base + 7u] = 0u;
    } else if (stage_ == DigitStage::LiftCascade) {
        if (stage_ms_ < cfg_.lift_pulse_ms) {
            // Phase 3a: Pull ferrofluid bolus out of bottom pool with P20/15 lift coil @ 100%
            duties_[base + 7u] = cfg_.peak_duty_pct;
        } else {
            const uint8_t* tiers    = h10_12h ? kCascadeTiers12hH10.data() : kCascadeTiers.data();
            const uint8_t  tier_cnt = h10_12h ? static_cast<uint8_t>(kCascadeTiers12hH10.size())
                                              : static_cast<uint8_t>(kCascadeTiers.size());
            // Phase 3b: Walk bolus bottom-up with donor/receiver overlap
            const uint32_t step = (stage_ms_ - cfg_.lift_pulse_ms) / cfg_.cascade_overlap_ms;
            const uint8_t recv_tier = static_cast<uint8_t>(step < tier_cnt ? step : tier_cnt - 1u);

            // Donor coil stays ON during overlap so liquid tether does not snap
            if (recv_tier == 0u) {
                duties_[base + 7u] = cfg_.peak_duty_pct;  // Lift is donor into lowest populated tier
            } else {
                const uint8_t donor_mask = tiers[recv_tier - 1u];
                for (uint8_t bit = 0; bit < 7u; ++bit) {
                    if ((donor_mask & (1u << bit)) != 0u) {
                        duties_[base + bit] = cfg_.peak_duty_pct;
                    }
                }
            }

            // Receiver tier energized @ peak duty to pull bolus upward
            const uint8_t recv_mask = tiers[recv_tier];
            for (uint8_t bit = 0; bit < 7u; ++bit) {
                if ((recv_mask & (1u << bit)) != 0u) {
                    duties_[base + bit] = cfg_.peak_duty_pct;
                }
            }

            // Keep already-passed target segments anchored at hold duty
            for (uint8_t t = 0; t < recv_tier; ++t) {
                const uint8_t keep = static_cast<uint8_t>(to_mask_ & tiers[t]);
                for (uint8_t bit = 0; bit < 7u; ++bit) {
                    const uint8_t ch = static_cast<uint8_t>(base + bit);
                    if ((keep & (1u << bit)) != 0u && duties_[ch] == 0u) {
                        duties_[ch] = cfg_.effective_hold(ch);
                    }
                }
            }
        }
    } else if (stage_ == DigitStage::SnapHold) {
        // Stage 4: 100% crisp alignment snap on all target segments; lift coil OFF
        for (uint8_t bit = 0; bit < 7u; ++bit) {
            duties_[base + bit] = ((to_mask_ & (1u << bit)) != 0u) ? cfg_.peak_duty_pct : 0u;
        }
        duties_[base + 7u] = 0u;
    }
}

void DigitChoreographyFsm::compute_duties() noexcept {
    if (mode_ == OperatingMode::ManualBench) {
        duties_ = manual_duties_;
        return;
    }

    for (uint8_t d = 0; d < hw::NUM_DIGITS; ++d) {
        if (static_cast<int8_t>(d) == active_digit_) {
            apply_transition_digit(d);
        } else {
            apply_digit_hold(d, current_.value[d]);
        }
    }
}

DriveTelemetry DigitChoreographyFsm::snapshot(float rail_v, uint32_t dma_swaps) const noexcept {
    DriveTelemetry t{};
    t.mode              = mode_;
    t.current_digits    = current_;
    t.target_digits     = target_;
    t.active_duties     = duties_;
    t.est_rail_amps     = estimate_rail_current_a(duties_, rail_v);
    t.est_coil_watts    = estimate_coil_power_w(duties_, rail_v);
    t.transitions_count = transitions_completed_;
    t.dma_swaps         = dma_swaps;
    t.transition_busy   = (active_digit_ >= 0);
    return t;
}

}  // namespace ferro
