/*
 * PROJECT:     ReactOS Windows.Gaming.Input
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Force feedback effects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "gaminginput.hpp"
#include <cmath>
#include <limits>

namespace
{
    /* Subnormal values count as zero, as Windows treats them */
    FLOAT
    Flush(
        _In_ FLOAT Value)
    {
        return std::fpclassify(Value) == FP_SUBNORMAL ? 0.0f : Value;
    }

    BOOL
    IsFinite(
        _In_ const wfn::Vector3 &Vector)
    {
        return std::isfinite(Vector.X) && std::isfinite(Vector.Y) && std::isfinite(Vector.Z);
    }

    wfn::Vector3
    Flush(
        _In_ const wfn::Vector3 &Vector)
    {
        return { Flush(Vector.X), Flush(Vector.Y), Flush(Vector.Z) };
    }

    /* Largest component of a vector, by size */
    FLOAT
    Largest(
        _In_ const wfn::Vector3 &Vector)
    {
        return std::max({ std::fabs(Vector.X), std::fabs(Vector.Y), std::fabs(Vector.Z) });
    }

    /* The phases of an envelope, checked the same way by every effect that has one */
    struct ENVELOPE
    {
        FLOAT AttackGain = 0.0f;
        FLOAT SustainGain = 1.0f;
        FLOAT ReleaseGain = 0.0f;
        INT64 StartDelay = 0;
        INT64 AttackDuration = 0;
        INT64 SustainDuration = 0;
        INT64 ReleaseDuration = 0;
        UINT32 RepeatCount = 1;
    };

    BOOL
    EnvelopeTimesValid(
        _In_ const ENVELOPE &Envelope)
    {
        const INT64 Most = std::numeric_limits<INT64>::max();

        if (Envelope.AttackGain < 0.0f || Envelope.SustainGain < 0.0f || Envelope.ReleaseGain < 0.0f)
            return FALSE;
        if (Envelope.StartDelay < 0 || Envelope.AttackDuration < 0 || Envelope.SustainDuration < 0 || Envelope.ReleaseDuration < 0)
            return FALSE;
        if (Most - Envelope.AttackDuration < Envelope.SustainDuration)
            return FALSE;
        return Most - Envelope.AttackDuration - Envelope.SustainDuration >= Envelope.ReleaseDuration;
    }

    /* A phase that lasts may not push the force past full strength */
    BOOL
    EnvelopeFits(
        _In_ const ENVELOPE &Envelope,
        _In_ FLOAT Peak)
    {
        if (Envelope.AttackDuration && Peak * Envelope.AttackGain > 1.0f)
            return FALSE;
        if (Envelope.SustainDuration && Peak * Envelope.SustainGain > 1.0f)
            return FALSE;
        return !Envelope.ReleaseDuration || Peak * Envelope.ReleaseGain <= 1.0f;
    }

    /*
     * Gain, state and start and stop of every effect. A motor would load the effect; with none in this
     * module the effect stays stopped and refuses to start.
     */
    template <class Derived, class Specific>
    class Effect : public rt::Object<Derived, wgf::IForceFeedbackEffect, Specific>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;

        STDMETHODIMP
        get_Gain(
            DOUBLE *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Hold(m_Lock);
            *Value = m_Gain;
            return S_OK;
        }

        /* Without a motor the new gain is only remembered, which Windows reports as S_FALSE */
        STDMETHODIMP
        put_Gain(
            DOUBLE Value) override
        {
            if (Value < 0.0 || Value > 1.0)
                return E_INVALIDARG;
            std::scoped_lock Hold(m_Lock);
            m_Gain = Value;
            return S_FALSE;
        }

        STDMETHODIMP
        get_State(
            wgf::ForceFeedbackEffectState *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = wgf::ForceFeedbackEffectState_Stopped;
            return S_OK;
        }

        STDMETHODIMP
        Start() override
        {
            return GI_E_EFFECT_NOT_LOADED;
        }

        STDMETHODIMP
        Stop() override
        {
            return GI_E_EFFECT_NOT_LOADED;
        }

    protected:
        std::mutex m_Lock;
        DOUBLE m_Gain = 1.0;
        wfn::Vector3 m_Vector = {};
        ENVELOPE m_Envelope;
    };

    class ConstantForceEffect final : public Effect<ConstantForceEffect, wgf::IConstantForceEffect>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.ForceFeedback.ConstantForceEffect"; }

        STDMETHODIMP
        SetParameters(
            wfn::Vector3 Vector,
            wf::TimeSpan Duration) override
        {
            if (!IsFinite(Vector))
                return E_INVALIDARG;
            Vector = Flush(Vector);
            if (Largest(Vector) > 1.0f || Duration.Duration < 0)
                return E_INVALIDARG;

            std::scoped_lock Hold(m_Lock);
            m_Vector = Vector;
            m_Envelope = ENVELOPE();
            m_Envelope.SustainDuration = Duration.Duration;
            return S_OK;
        }

        STDMETHODIMP
        SetParametersWithEnvelope(
            wfn::Vector3 Vector,
            FLOAT AttackGain,
            FLOAT SustainGain,
            FLOAT ReleaseGain,
            wf::TimeSpan StartDelay,
            wf::TimeSpan AttackDuration,
            wf::TimeSpan SustainDuration,
            wf::TimeSpan ReleaseDuration,
            UINT32 RepeatCount) override
        {
            if (!IsFinite(Vector) || !std::isfinite(AttackGain) || !std::isfinite(SustainGain) || !std::isfinite(ReleaseGain))
                return E_INVALIDARG;

            Vector = Flush(Vector);
            const ENVELOPE Envelope = { Flush(AttackGain), Flush(SustainGain), Flush(ReleaseGain), StartDelay.Duration,
                                        AttackDuration.Duration, SustainDuration.Duration, ReleaseDuration.Duration, RepeatCount };
            if (Largest(Vector) > 1.0f || !EnvelopeTimesValid(Envelope) || !RepeatCount || !EnvelopeFits(Envelope, Largest(Vector)))
                return E_INVALIDARG;

            std::scoped_lock Hold(m_Lock);
            m_Vector = Vector;
            m_Envelope = Envelope;
            return S_OK;
        }
    };

    class RampForceEffect final : public Effect<RampForceEffect, wgf::IRampForceEffect>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.ForceFeedback.RampForceEffect"; }

        STDMETHODIMP
        SetParameters(
            wfn::Vector3 StartVector,
            wfn::Vector3 EndVector,
            wf::TimeSpan Duration) override
        {
            if (!IsFinite(StartVector) || !IsFinite(EndVector))
                return E_INVALIDARG;
            StartVector = Flush(StartVector);
            EndVector = Flush(EndVector);
            if (Largest(StartVector) > 1.0f || Largest(EndVector) > 1.0f || Duration.Duration < 0)
                return E_INVALIDARG;

            std::scoped_lock Hold(m_Lock);
            m_Vector = StartVector;
            m_End = EndVector;
            m_Envelope = ENVELOPE();
            m_Envelope.SustainDuration = Duration.Duration;
            return S_OK;
        }

        /* Unlike the constant effect, a repeat count of zero is taken */
        STDMETHODIMP
        SetParametersWithEnvelope(
            wfn::Vector3 StartVector,
            wfn::Vector3 EndVector,
            FLOAT AttackGain,
            FLOAT SustainGain,
            FLOAT ReleaseGain,
            wf::TimeSpan StartDelay,
            wf::TimeSpan AttackDuration,
            wf::TimeSpan SustainDuration,
            wf::TimeSpan ReleaseDuration,
            UINT32 RepeatCount) override
        {
            if (!IsFinite(StartVector) || !IsFinite(EndVector) || !std::isfinite(AttackGain) || !std::isfinite(SustainGain) ||
                !std::isfinite(ReleaseGain))
            {
                return E_INVALIDARG;
            }

            StartVector = Flush(StartVector);
            EndVector = Flush(EndVector);
            const ENVELOPE Envelope = { Flush(AttackGain), Flush(SustainGain), Flush(ReleaseGain), StartDelay.Duration,
                                        AttackDuration.Duration, SustainDuration.Duration, ReleaseDuration.Duration, RepeatCount };
            const FLOAT Peak = std::max(Largest(StartVector), Largest(EndVector));
            if (Peak > 1.0f || !EnvelopeTimesValid(Envelope) || !EnvelopeFits(Envelope, Peak))
                return E_INVALIDARG;

            std::scoped_lock Hold(m_Lock);
            m_Vector = StartVector;
            m_End = EndVector;
            m_Envelope = Envelope;
            return S_OK;
        }

    private:
        wfn::Vector3 m_End = {};
    };

    class PeriodicForceEffect final : public Effect<PeriodicForceEffect, wgf::IPeriodicForceEffect>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.ForceFeedback.PeriodicForceEffect"; }

        explicit PeriodicForceEffect(
            wgf::PeriodicForceEffectKind Kind) noexcept : m_Kind(Kind)
        {
        }

        STDMETHODIMP
        get_Kind(
            wgf::PeriodicForceEffectKind *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Kind;
            return S_OK;
        }

        /* The bias shifts the wave, so bias and amplitude together must stay within full strength */
        STDMETHODIMP
        SetParameters(
            wfn::Vector3 Vector,
            FLOAT Frequency,
            FLOAT Phase,
            FLOAT Bias,
            wf::TimeSpan Duration) override
        {
            if (!IsFinite(Vector) || !std::isfinite(Frequency) || !std::isfinite(Phase) || !std::isfinite(Bias))
                return E_INVALIDARG;

            Vector = Flush(Vector);
            Phase = Flush(Phase);
            Bias = Flush(Bias);
            const FLOAT Peak = Largest(Vector);
            if (Peak > 1.0f || std::fabs(Bias) > 1.0f || Duration.Duration < 0 || std::fabs(Bias) + Peak > 1.0f || Phase < 0.0f ||
                Phase > 1.0f)
            {
                return E_INVALIDARG;
            }

            std::scoped_lock Hold(m_Lock);
            m_Vector = Vector;
            m_Frequency = Flush(Frequency);
            m_Phase = Phase;
            m_Bias = Bias;
            m_Envelope = ENVELOPE();
            m_Envelope.SustainDuration = Duration.Duration;
            return S_OK;
        }

        /* Here Windows weighs each phase gain against bias times amplitude */
        STDMETHODIMP
        SetParametersWithEnvelope(
            wfn::Vector3 Vector,
            FLOAT Frequency,
            FLOAT Phase,
            FLOAT Bias,
            FLOAT AttackGain,
            FLOAT SustainGain,
            FLOAT ReleaseGain,
            wf::TimeSpan StartDelay,
            wf::TimeSpan AttackDuration,
            wf::TimeSpan SustainDuration,
            wf::TimeSpan ReleaseDuration,
            UINT32 RepeatCount) override
        {
            if (!IsFinite(Vector) || !std::isfinite(Frequency) || !std::isfinite(Phase) || !std::isfinite(Bias) ||
                !std::isfinite(AttackGain) || !std::isfinite(SustainGain) || !std::isfinite(ReleaseGain))
            {
                return E_INVALIDARG;
            }

            Vector = Flush(Vector);
            Phase = Flush(Phase);
            Bias = Flush(Bias);
            const ENVELOPE Envelope = { Flush(AttackGain), Flush(SustainGain), Flush(ReleaseGain), StartDelay.Duration,
                                        AttackDuration.Duration, SustainDuration.Duration, ReleaseDuration.Duration, RepeatCount };
            if (Largest(Vector) > 1.0f || std::fabs(Bias) > 1.0f || !EnvelopeTimesValid(Envelope) || Phase < 0.0f || Phase > 1.0f ||
                !EnvelopeFits(Envelope, std::fabs(Bias) * Largest(Vector)))
            {
                return E_INVALIDARG;
            }

            std::scoped_lock Hold(m_Lock);
            m_Vector = Vector;
            m_Frequency = Flush(Frequency);
            m_Phase = Phase;
            m_Bias = Bias;
            m_Envelope = Envelope;
            return S_OK;
        }

    private:
        wgf::PeriodicForceEffectKind m_Kind;
        FLOAT m_Frequency = 0.0f;
        FLOAT m_Phase = 0.0f;
        FLOAT m_Bias = 0.0f;
    };

    class ConditionForceEffect final : public Effect<ConditionForceEffect, wgf::IConditionForceEffect>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.ForceFeedback.ConditionForceEffect"; }

        explicit ConditionForceEffect(
            wgf::ConditionForceEffectKind Kind) noexcept : m_Kind(Kind)
        {
        }

        STDMETHODIMP
        get_Kind(
            wgf::ConditionForceEffectKind *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Kind;
            return S_OK;
        }

        /* Coefficients may be infinite but not NaN; magnitudes and dead zone run 0 to 1, bias -1 to 1 */
        STDMETHODIMP
        SetParameters(
            wfn::Vector3 Direction,
            FLOAT PositiveCoefficient,
            FLOAT NegativeCoefficient,
            FLOAT MaxPositiveMagnitude,
            FLOAT MaxNegativeMagnitude,
            FLOAT DeadZone,
            FLOAT Bias) override
        {
            if (!IsFinite(Direction) || std::isnan(PositiveCoefficient) || std::isnan(NegativeCoefficient) ||
                !std::isfinite(MaxPositiveMagnitude) || !std::isfinite(MaxNegativeMagnitude) || !std::isfinite(DeadZone) ||
                !std::isfinite(Bias))
            {
                return E_INVALIDARG;
            }

            MaxPositiveMagnitude = Flush(MaxPositiveMagnitude);
            MaxNegativeMagnitude = Flush(MaxNegativeMagnitude);
            DeadZone = Flush(DeadZone);
            Bias = Flush(Bias);
            if (MaxPositiveMagnitude < 0.0f || MaxPositiveMagnitude > 1.0f || MaxNegativeMagnitude < 0.0f || MaxNegativeMagnitude > 1.0f ||
                DeadZone < 0.0f || DeadZone > 1.0f || std::fabs(Bias) > 1.0f)
            {
                return E_INVALIDARG;
            }

            std::scoped_lock Hold(m_Lock);
            m_Vector = Flush(Direction);
            m_Coefficients[0] = Flush(PositiveCoefficient);
            m_Coefficients[1] = Flush(NegativeCoefficient);
            m_Magnitudes[0] = MaxPositiveMagnitude;
            m_Magnitudes[1] = MaxNegativeMagnitude;
            m_DeadZone = DeadZone;
            m_Bias = Bias;
            return S_OK;
        }

    private:
        wgf::ConditionForceEffectKind m_Kind;
        FLOAT m_Coefficients[2] = {};
        FLOAT m_Magnitudes[2] = {};
        FLOAT m_DeadZone = 0.0f;
        FLOAT m_Bias = 0.0f;
    };

    /* Factories of the effects made without arguments; Windows does not make these agile */
    template <class T>
    class PlainEffectFactory final : public rt::ActivationFactory<PlainEffectFactory<T>>
    {
    public:
        static const wchar_t *ClassName() { return T::ClassName(); }

        BOOL
        Agile() const noexcept
        {
            return FALSE;
        }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            return rt::MakeAs<IInspectable>(new (std::nothrow) T(), Instance);
        }
    };

    class ConditionFactory final : public rt::ActivationFactory<ConditionFactory, wgf::IConditionForceEffectFactory>
    {
    public:
        static const wchar_t *ClassName() { return ConditionForceEffect::ClassName(); }

        STDMETHODIMP
        CreateInstance(
            wgf::ConditionForceEffectKind Kind,
            wgf::IForceFeedbackEffect **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (Kind < wgf::ConditionForceEffectKind_Spring || Kind > wgf::ConditionForceEffectKind_Friction)
                return E_INVALIDARG;
            return rt::MakeAs<wgf::IForceFeedbackEffect>(new (std::nothrow) ConditionForceEffect(Kind), Value);
        }
    };

    class PeriodicFactory final : public rt::ActivationFactory<PeriodicFactory, wgf::IPeriodicForceEffectFactory>
    {
    public:
        static const wchar_t *ClassName() { return PeriodicForceEffect::ClassName(); }

        STDMETHODIMP
        CreateInstance(
            wgf::PeriodicForceEffectKind Kind,
            wgf::IForceFeedbackEffect **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (Kind < wgf::PeriodicForceEffectKind_SquareWave || Kind > wgf::PeriodicForceEffectKind_SawtoothWaveDown)
                return E_INVALIDARG;
            return rt::MakeAs<wgf::IForceFeedbackEffect>(new (std::nothrow) PeriodicForceEffect(Kind), Value);
        }
    };
}

HRESULT
GiCreateConstantForceEffectFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<PlainEffectFactory<ConstantForceEffect>>(Factory);
}

HRESULT
GiCreateRampForceEffectFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<PlainEffectFactory<RampForceEffect>>(Factory);
}

HRESULT
GiCreateConditionForceEffectFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<ConditionFactory>(Factory);
}

HRESULT
GiCreatePeriodicForceEffectFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<PeriodicFactory>(Factory);
}
