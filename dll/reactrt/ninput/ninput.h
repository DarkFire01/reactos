/*
 * PROJECT:     ReactOS Interaction Context Engine
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private definitions shared by the ninput.dll sources
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <stdarg.h>
#include <float.h>
#include <math.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <wingdi.h>
#include <winreg.h>

/* Public interaction context types, mirroring interactioncontext.h from the Windows SDK. */

typedef enum INTERACTION_ID
{
    INTERACTION_ID_NONE = 0,
    INTERACTION_ID_MANIPULATION = 1,
    INTERACTION_ID_TAP = 2,
    INTERACTION_ID_SECONDARY_TAP = 3,
    INTERACTION_ID_HOLD = 4,
    INTERACTION_ID_DRAG = 5,
    INTERACTION_ID_CROSS_SLIDE = 6,
    INTERACTION_ID_MAX = 0xFFFFFFFF
} INTERACTION_ID;

typedef enum INTERACTION_FLAGS
{
    INTERACTION_FLAG_NONE = 0,
    INTERACTION_FLAG_BEGIN = 1,
    INTERACTION_FLAG_END = 2,
    INTERACTION_FLAG_CANCEL = 4,
    INTERACTION_FLAG_INERTIA = 8,
    INTERACTION_FLAG_MAX = 0xFFFFFFFF
} INTERACTION_FLAGS;

typedef enum INTERACTION_CONFIGURATION_FLAGS
{
    INTERACTION_CONFIGURATION_FLAG_NONE = 0,
    INTERACTION_CONFIGURATION_FLAG_MANIPULATION = 0x1,
    INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_X = 0x2,
    INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_Y = 0x4,
    INTERACTION_CONFIGURATION_FLAG_MANIPULATION_ROTATION = 0x8,
    INTERACTION_CONFIGURATION_FLAG_MANIPULATION_SCALING = 0x10,
    INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_INERTIA = 0x20,
    INTERACTION_CONFIGURATION_FLAG_MANIPULATION_ROTATION_INERTIA = 0x40,
    INTERACTION_CONFIGURATION_FLAG_MANIPULATION_SCALING_INERTIA = 0x80,
    INTERACTION_CONFIGURATION_FLAG_MANIPULATION_RAILS_X = 0x100,
    INTERACTION_CONFIGURATION_FLAG_MANIPULATION_RAILS_Y = 0x200,
    INTERACTION_CONFIGURATION_FLAG_MANIPULATION_EXACT = 0x400,
    INTERACTION_CONFIGURATION_FLAG_MANIPULATION_MULTIPLE_FINGER_PANNING = 0x800,
    INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE = 0x1,
    INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_HORIZONTAL = 0x2,
    INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_SELECT = 0x4,
    INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_SPEED_BUMP = 0x8,
    INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_REARRANGE = 0x10,
    INTERACTION_CONFIGURATION_FLAG_CROSS_SLIDE_EXACT = 0x20,
    INTERACTION_CONFIGURATION_FLAG_TAP = 0x1,
    INTERACTION_CONFIGURATION_FLAG_TAP_DOUBLE = 0x2,
    INTERACTION_CONFIGURATION_FLAG_TAP_MULTIPLE_FINGER = 0x4,
    INTERACTION_CONFIGURATION_FLAG_SECONDARY_TAP = 0x1,
    INTERACTION_CONFIGURATION_FLAG_HOLD = 0x1,
    INTERACTION_CONFIGURATION_FLAG_HOLD_MOUSE = 0x2,
    INTERACTION_CONFIGURATION_FLAG_HOLD_MULTIPLE_FINGER = 0x4,
    INTERACTION_CONFIGURATION_FLAG_DRAG = 0x1,
    INTERACTION_CONFIGURATION_FLAG_MAX = 0xFFFFFFFF
} INTERACTION_CONFIGURATION_FLAGS;

typedef enum INERTIA_PARAMETER
{
    INERTIA_PARAMETER_TRANSLATION_DECELERATION = 1,
    INERTIA_PARAMETER_TRANSLATION_DISPLACEMENT = 2,
    INERTIA_PARAMETER_ROTATION_DECELERATION = 3,
    INERTIA_PARAMETER_ROTATION_ANGLE = 4,
    INERTIA_PARAMETER_EXPANSION_DECELERATION = 5,
    INERTIA_PARAMETER_EXPANSION_EXPANSION = 6,
    INERTIA_PARAMETER_MAX = 0xFFFFFFFF
} INERTIA_PARAMETER;

typedef enum INTERACTION_STATE
{
    INTERACTION_STATE_IDLE = 0,
    INTERACTION_STATE_IN_INTERACTION = 1,
    INTERACTION_STATE_POSSIBLE_DOUBLE_TAP = 2,
    INTERACTION_STATE_MAX = 0xFFFFFFFF
} INTERACTION_STATE;

typedef enum INTERACTION_CONTEXT_PROPERTY
{
    INTERACTION_CONTEXT_PROPERTY_MEASUREMENT_UNITS = 1,
    INTERACTION_CONTEXT_PROPERTY_INTERACTION_UI_FEEDBACK = 2,
    INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS = 3,
    INTERACTION_CONTEXT_PROPERTY_MAX = 0xFFFFFFFF
} INTERACTION_CONTEXT_PROPERTY;

typedef enum CROSS_SLIDE_THRESHOLD
{
    CROSS_SLIDE_THRESHOLD_SELECT_START = 0,
    CROSS_SLIDE_THRESHOLD_SPEED_BUMP_START = 1,
    CROSS_SLIDE_THRESHOLD_SPEED_BUMP_END = 2,
    CROSS_SLIDE_THRESHOLD_REARRANGE_START = 3,
    CROSS_SLIDE_THRESHOLD_COUNT = 4,
    CROSS_SLIDE_THRESHOLD_MAX = 0xFFFFFFFF
} CROSS_SLIDE_THRESHOLD;

typedef enum CROSS_SLIDE_FLAGS
{
    CROSS_SLIDE_FLAGS_NONE = 0,
    CROSS_SLIDE_FLAGS_SELECT = 1,
    CROSS_SLIDE_FLAGS_SPEED_BUMP = 2,
    CROSS_SLIDE_FLAGS_REARRANGE = 4,
    CROSS_SLIDE_FLAGS_MAX = 0xFFFFFFFF
} CROSS_SLIDE_FLAGS;

typedef enum MOUSE_WHEEL_PARAMETER
{
    MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_X = 1,
    MOUSE_WHEEL_PARAMETER_CHAR_TRANSLATION_Y = 2,
    MOUSE_WHEEL_PARAMETER_DELTA_SCALE = 3,
    MOUSE_WHEEL_PARAMETER_DELTA_ROTATION = 4,
    MOUSE_WHEEL_PARAMETER_PAGE_TRANSLATION_X = 5,
    MOUSE_WHEEL_PARAMETER_PAGE_TRANSLATION_Y = 6,
    MOUSE_WHEEL_PARAMETER_MAX = 0xFFFFFFFF
} MOUSE_WHEEL_PARAMETER;

typedef enum TAP_PARAMETER
{
    TAP_PARAMETER_MIN_CONTACT_COUNT = 0,
    TAP_PARAMETER_MAX_CONTACT_COUNT = 1,
    TAP_PARAMETER_MAX = 0xFFFFFFFF
} TAP_PARAMETER;

typedef enum HOLD_PARAMETER
{
    HOLD_PARAMETER_MIN_CONTACT_COUNT = 0,
    HOLD_PARAMETER_MAX_CONTACT_COUNT = 1,
    HOLD_PARAMETER_THRESHOLD_RADIUS = 2,
    HOLD_PARAMETER_THRESHOLD_START_DELAY = 3,
    HOLD_PARAMETER_MAX = 0xFFFFFFFF
} HOLD_PARAMETER;

typedef enum TRANSLATION_PARAMETER
{
    TRANSLATION_PARAMETER_MIN_CONTACT_COUNT = 0,
    TRANSLATION_PARAMETER_MAX_CONTACT_COUNT = 1,
    TRANSLATION_PARAMETER_MAX = 0xFFFFFFFF
} TRANSLATION_PARAMETER;

typedef enum MANIPULATION_RAILS_STATE
{
    MANIPULATION_RAILS_STATE_UNDECIDED = 0,
    MANIPULATION_RAILS_STATE_FREE = 1,
    MANIPULATION_RAILS_STATE_RAILED = 2,
    MANIPULATION_RAILS_STATE_MAX = 0xFFFFFFFF
} MANIPULATION_RAILS_STATE;

typedef struct MANIPULATION_TRANSFORM
{
    float translationX;
    float translationY;
    float scale;
    float expansion;
    float rotation;
} MANIPULATION_TRANSFORM;

typedef struct MANIPULATION_VELOCITY
{
    float velocityX;
    float velocityY;
    float velocityExpansion;
    float velocityAngular;
} MANIPULATION_VELOCITY;

typedef struct INTERACTION_ARGUMENTS_MANIPULATION
{
    MANIPULATION_TRANSFORM delta;
    MANIPULATION_TRANSFORM cumulative;
    MANIPULATION_VELOCITY velocity;
    MANIPULATION_RAILS_STATE railsState;
} INTERACTION_ARGUMENTS_MANIPULATION;

typedef struct INTERACTION_ARGUMENTS_TAP
{
    UINT32 count;
} INTERACTION_ARGUMENTS_TAP;

typedef struct INTERACTION_ARGUMENTS_CROSS_SLIDE
{
    CROSS_SLIDE_FLAGS flags;
} INTERACTION_ARGUMENTS_CROSS_SLIDE;

typedef union INTERACTION_ARGUMENTS
{
    INTERACTION_ARGUMENTS_MANIPULATION manipulation;
    INTERACTION_ARGUMENTS_TAP tap;
    INTERACTION_ARGUMENTS_CROSS_SLIDE crossSlide;
} INTERACTION_ARGUMENTS;

typedef struct INTERACTION_CONTEXT_OUTPUT
{
    INTERACTION_ID interactionId;
    INTERACTION_FLAGS interactionFlags;
    POINTER_INPUT_TYPE inputType;
    float x;
    float y;
    INTERACTION_ARGUMENTS arguments;
} INTERACTION_CONTEXT_OUTPUT;

typedef struct INTERACTION_CONTEXT_OUTPUT2
{
    INTERACTION_ID interactionId;
    INTERACTION_FLAGS interactionFlags;
    POINTER_INPUT_TYPE inputType;
    UINT32 contactCount;
    UINT32 currentContactCount;
    float x;
    float y;
    INTERACTION_ARGUMENTS arguments;
} INTERACTION_CONTEXT_OUTPUT2;

typedef struct INTERACTION_CONTEXT_CONFIGURATION
{
    INTERACTION_ID interactionId;
    INTERACTION_CONFIGURATION_FLAGS enable;
} INTERACTION_CONTEXT_CONFIGURATION;

typedef struct CROSS_SLIDE_PARAMETER
{
    CROSS_SLIDE_THRESHOLD threshold;
    float distance;
} CROSS_SLIDE_PARAMETER;

typedef VOID (CALLBACK *INTERACTION_CONTEXT_OUTPUT_CALLBACK)(
    _In_opt_ PVOID clientData,
    _In_reads_(1) const INTERACTION_CONTEXT_OUTPUT *output);

typedef VOID (CALLBACK *INTERACTION_CONTEXT_OUTPUT_CALLBACK2)(
    _In_opt_ PVOID clientData,
    _In_reads_(1) const INTERACTION_CONTEXT_OUTPUT2 *output);

DECLARE_HANDLE(HINTERACTIONCONTEXT);

/* Pointer structures the platform SDK in this tree does not define yet. */

typedef struct _NI_POINTER_PEN_INFO
{
    POINTER_INFO pointerInfo;
    UINT32 penFlags;
    UINT32 penMask;
    UINT32 pressure;
    UINT32 rotation;
    INT32 tiltX;
    INT32 tiltY;
} NI_POINTER_PEN_INFO;

typedef struct _NI_POINTER_TYPE_INFO
{
    POINTER_INPUT_TYPE type;
    union
    {
        POINTER_TOUCH_INFO touchInfo;
        NI_POINTER_PEN_INFO penInfo;
    } Info;
} NI_POINTER_TYPE_INFO;

#define NI_DEVICE_INTEGRATED_PEN 1

typedef struct _NI_POINTER_DEVICE_INFO
{
    DWORD displayOrientation;
    HANDLE device;
    DWORD pointerDeviceType;
    HMONITOR monitor;
    ULONG startingCursorId;
    USHORT maxActiveContacts;
    WCHAR productString[520];
} NI_POINTER_DEVICE_INFO;

typedef BOOL (WINAPI *PFN_GET_POINTER_DEVICES)(UINT32 *, NI_POINTER_DEVICE_INFO *);

/* HRESULTs of the input facility. */
#define NI_E_OUT_OF_ORDER        ((HRESULT)0x80400000L)
#define NI_E_REENTRANCY          ((HRESULT)0x80400001L)
#define NI_E_MULTIMODAL          ((HRESULT)0x80400002L)
#define NI_E_PACKET              ((HRESULT)0x80400003L)
#define NI_E_FRAME               ((HRESULT)0x80400004L)
#define NI_E_HISTORY             ((HRESULT)0x80400005L)
#define NI_E_DEVICE_INFO         ((HRESULT)0x80400006L)
#define NI_E_ILLEGAL_STATE       ((HRESULT)0x8000000EL)
#define NI_S_OTHER_CALLBACK      ((HRESULT)183)

/* Digitizer kinds, one bit each, and the engine slot order used for every per kind table. */
#define NI_KIND_PEN              0x1
#define NI_KIND_MOUSE            0x2
#define NI_KIND_TOUCH            0x4
#define NI_KIND_TOUCHPAD         0x8
#define NI_KIND_NONE             0xFFFFFFFF

#define NI_SLOT_TOUCH            0
#define NI_SLOT_MOUSE            1
#define NI_SLOT_PEN              2
#define NI_SLOT_TOUCHPAD         3
#define NI_SLOT_COUNT            4

/* Engine input flags. */
#define NI_IN_RANGE              0x0001
#define NI_IN_CONTACT            0x0002
#define NI_IN_BUTTON             0x0004
#define NI_IN_WHEEL              0x0010
#define NI_IN_HWHEEL             0x0020
#define NI_IN_CTRL               0x0040
#define NI_IN_CTRL_SHIFT         0x0080
#define NI_IN_CANCEL             0x0100
#define NI_IN_THUMB              0x0400

/* Engine output kinds. */
#define NI_OUT_GROUP             0
#define NI_OUT_MANIPULATION      6
#define NI_OUT_HOLD              7
#define NI_OUT_TAP               8
#define NI_OUT_DRAG              11
#define NI_OUT_CROSS_SLIDE       12
#define NI_OUT_HOLD_VISUAL       0x80000002

/* Engine output flags. */
#define NI_OF_BEGIN              0x0001
#define NI_OF_END                0x0002
#define NI_OF_CANCEL             0x0004
#define NI_OF_INERTIA            0x0008
#define NI_OF_DOUBLE             0x0020
#define NI_OF_SECONDARY          0x0040
#define NI_OF_CS_SELECT          0x0080
#define NI_OF_CS_SPEED_BUMP      0x0100
#define NI_OF_CS_REARRANGE       0x0200
#define NI_OF_RAILED             0x0400
#define NI_OF_FREE               0x0800

#define NI_PI                    3.14159265358979323846
#define NI_HIMETRIC_PER_INCH     2540
#define NI_MAX_RESULTS           32
#define NI_UNLIMITED             (-1)

typedef struct _NI_INPUT
{
    UINT32 PointerId;
    ULONG Flags;
    LONG X;
    LONG Y;
    ULONG Time;
    LONG Data;
    FLOAT ThumbScore;
    LONG ScaleNum;
    LONG ScaleDen;
} NI_INPUT, *PNI_INPUT;

typedef struct _NI_OUTPUT
{
    ULONG Kind;
    ULONG Flags;
    FLOAT X;
    FLOAT Y;
    MANIPULATION_TRANSFORM Delta;
    MANIPULATION_TRANSFORM Cumulative;
    MANIPULATION_VELOCITY Velocity;
} NI_OUTPUT, *PNI_OUTPUT;

/** @brief What one digitizer kind is allowed to recognize, derived from the public configuration. */
typedef struct _NI_KIND_CONFIG
{
    ULONG Manipulation;
    BOOLEAN ManipulationProcessing;
    BOOLEAN Hold;
    BOOLEAN HoldMultiple;
    BOOLEAN HoldVisual;
    BOOLEAN Tap;
    BOOLEAN DoubleTap;
    BOOLEAN SecondaryTap;
    BOOLEAN TapMultiple;
    BOOLEAN Drag;
    ULONG CrossSlide;
} NI_KIND_CONFIG, *PNI_KIND_CONFIG;

/** @brief Tap timing and geometry used for double tap detection. */
typedef struct _NI_TAP_LIMITS
{
    LONG MaxDuration;
    LONG MaxBox;
    LONG MaxGap;
    LONG MaxDistance;
} NI_TAP_LIMITS;

/** @brief Touch and touchpad thresholds. */
typedef struct _NI_TOUCH_PARAMS
{
    LONG TapMin;
    LONG TapMax;
    LONG HoldMin;
    LONG HoldMax;
    LONG HoldRadius;
    LONG DragRadius;
    LONG HoldDelay;
    LONG TranslationMin;
    LONG TranslationMax;
} NI_TOUCH_PARAMS, *PNI_TOUCH_PARAMS;

/** @brief Every tunable value the recognizers read. */
typedef struct _NI_PARAMS
{
    LONG PenBarrelRightClick;
    LONG PenHoldRadiusTenths;
    LONG PenSettleTime;
    LONG PenHoldVisualDelay;
    LONG PenLongHoldTime;
    LONG PenDoubleClickTime;
    LONG PenDoubleTapDistanceTenths;
    LONG PenDoubleTapTime;
    LONG PenMode;
    LONG PenFlickMode;
    LONG PenFlickTolerance;
    NI_TAP_LIMITS PenTaps;
    NI_TOUCH_PARAMS Touch;
    NI_TOUCH_PARAMS Touchpad;
    NI_TAP_LIMITS TouchTaps;
    LONG TouchHoldMode;
    LONG PanningDisabled;
    LONG InertiaEnabled;
    LONG MobileInertia;
    double MinimumVelocity;
    LONG ThumbFlick;
    double TouchpadFriction;
    LONG TouchpadEnabled;
    LONG PredictionLatency;
    LONG PredictionSampleTime;
    LONG PredictionHwTimestamp;
    LONG DelayConfiguration;
    LONG DelayDuration;
    LONG DragCx;
    LONG DragCy;
    LONG DoubleClickCx;
    LONG DoubleClickCy;
    LONG DoubleClickTime;
    LONG WheelChars;
    LONG WheelLines;
    LONG DpiX;
    LONG DpiY;
    double Friction;
} NI_PARAMS, *PNI_PARAMS;

/** @brief One inertia dimension request: 0 unset, negative deceleration, positive displacement. */
typedef struct _NI_INERTIA_REQUEST
{
    FLOAT Value[3];
} NI_INERTIA_REQUEST;

/** @brief Constant deceleration motion along one axis. */
typedef struct _NI_MOTION
{
    BOOLEAN Active;
    BOOLEAN Done;
    double Velocity;
    double Deceleration;
    double Duration;
    double Origin;
    double Displacement;
    double Current;
    double Minimum;
    double Start;
} NI_MOTION;

/** @brief Inertia after a manipulation ends. */
typedef struct _NI_INERTIA
{
    BOOLEAN Running;
    BOOLEAN OffsetSet;
    BOOLEAN StartedEvent;
    ULONG Rails;
    ULONG StartTime;
    ULONG LastTime;
    LONG TimerOffset;
    FLOAT X;
    FLOAT Y;
    double Radius;
    NI_MOTION Axis[4];
    MANIPULATION_TRANSFORM Cumulative;
    MANIPULATION_TRANSFORM Delta;
    MANIPULATION_VELOCITY Velocity;
} NI_INERTIA, *PNI_INERTIA;

typedef struct _NI_MANIP_CONTACT
{
    UINT32 Id;
    BOOLEAN Moved;
    FLOAT DownX;
    FLOAT DownY;
    FLOAT X;
    FLOAT Y;
    FLOAT CenterVecX;
    FLOAT CenterVecY;
    FLOAT PivotVecX;
    FLOAT PivotVecY;
} NI_MANIP_CONTACT;

typedef struct _NI_MANIP_SAMPLE
{
    FLOAT Value[4];
    ULONG Time;
} NI_MANIP_SAMPLE;

#define NI_MANIP_HISTORY         30
#define NI_MANIP_MAX_CONTACTS    32

#define NI_AXIS_TX               0x1
#define NI_AXIS_TY               0x2
#define NI_AXIS_SCALE            0x4
#define NI_AXIS_ROTATE           0x8

/** @brief Manipulation phase of a processor result. */
#define NI_PHASE_NONE            0
#define NI_PHASE_STARTED         1
#define NI_PHASE_DELTA           2
#define NI_PHASE_COMPLETED       3

typedef struct _NI_MANIP_RESULT
{
    ULONG Phase;
    ULONG Rails;
    FLOAT X;
    FLOAT Y;
    MANIPULATION_TRANSFORM Delta;
    MANIPULATION_TRANSFORM Cumulative;
    MANIPULATION_VELOCITY Velocity;
} NI_MANIP_RESULT, *PNI_MANIP_RESULT;

/** @brief Contact geometry tracker that turns contact motion into transforms. */
typedef struct _NI_MANIP
{
    NI_MANIP_CONTACT Contacts[NI_MANIP_MAX_CONTACTS];
    ULONG ContactCount;
    NI_MANIP_SAMPLE History[NI_MANIP_HISTORY];
    ULONG HistoryCount;
    ULONG HistoryHead;
    ULONG MinInterval;
    ULONG LastQueued;
    ULONG LastTime;
    BOOLEAN Started;
    BOOLEAN FirstReport;
    BOOLEAN Allowed;
    BOOLEAN BelowThreshold;
    BOOLEAN Reported;
    ULONG Axes;
    FLOAT PivotX;
    FLOAT PivotY;
    FLOAT PivotRadius;
    FLOAT MinRadius;
    FLOAT StartThreshold;
    FLOAT CenterX;
    FLOAT CenterY;
    FLOAT CumX;
    FLOAT CumY;
    FLOAT CumScale;
    FLOAT CumExpansion;
    FLOAT CumRotation;
    FLOAT LastRadius;
    FLOAT DeadX;
    FLOAT DeadY;
    BOOLEAN RailsX;
    BOOLEAN RailsY;
    BOOLEAN RailsMulti;
    BOOLEAN RailsForced;
    BOOLEAN Exact;
    BOOLEAN MultiPan;
    ULONG RailsState;
    BOOLEAN RailsDecided;
    FLOAT RailsOriginX;
    FLOAT RailsOriginY;
    FLOAT LockedX;
    FLOAT LockedY;
    NI_MANIP_RESULT Result;
} NI_MANIP, *PNI_MANIP;

/** @brief Animated mouse wheel scroll, zoom or rotate. */
typedef struct _NI_WHEEL
{
    FLOAT CharX;
    FLOAT CharY;
    FLOAT DeltaScale;
    FLOAT DeltaRotation;
    FLOAT PageX;
    FLOAT PageY;
    ULONG Mode;
    ULONG Direction;
    double Bezier[8];
    FLOAT Total;
    ULONG Start;
    FLOAT Remaining;
    ULONG LastTime;
    ULONG End;
    FLOAT Step;
    FLOAT Velocity;
    BOOLEAN SequenceOpen;
    BOOLEAN SequenceInertia;
    FLOAT SeqX;
    FLOAT SeqY;
    MANIPULATION_TRANSFORM SeqCumulative;
} NI_WHEEL, *PNI_WHEEL;

struct _NI_ENGINE;

/** @brief Translates recognizer events into begin and end bracketed outputs. */
typedef struct _NI_CONVERTER
{
    struct _NI_ENGINE *Engine;
    PNI_KIND_CONFIG Config;
    ULONG Current;
    BOOLEAN GroupOpen;
    BOOLEAN RightDrag;
} NI_CONVERTER, *PNI_CONVERTER;

/** @brief Tap history used to recognize the second tap of a double tap. */
typedef struct _NI_TAPS
{
    BOOLEAN LastWasTap;
    BOOLEAN Tracking;
    BOOLEAN WasDouble;
    ULONG DownTime;
    ULONG UpTime;
    LONG Left;
    LONG Top;
    LONG Right;
    LONG Bottom;
} NI_TAPS, *PNI_TAPS;

/** @brief Recognizer events, numbered to match the platform gesture event codes. */
#define NI_EV_NONE               0x00
#define NI_EV_DOWN               0x0F
#define NI_EV_TAP                0x10
#define NI_EV_DOUBLE_TAP         0x11
#define NI_EV_SECONDARY_TAP      0x12
#define NI_EV_DRAG               0x13
#define NI_EV_RIGHT_DRAG         0x14
#define NI_EV_HOLD_ENTER         0x15
#define NI_EV_HOLD_TIMEOUT       0x16
#define NI_EV_SILENT_MOVE        0x1E
#define NI_EV_DRAG_TAP           0x92
#define NI_EV_GESTURE_CONTACT    0x93
#define NI_EV_DRAG_END           0x98
#define NI_EV_SILENT_DRAG        0x99
#define NI_EV_DOWN_BEGIN         0x9A
#define NI_EV_HOLD_VISUAL        0x9B
#define NI_EV_RIGHT_DRAG_TAP     0xA2
#define NI_EV_HOLD_LEAVE         0xA3
#define NI_EV_HOLD_CANCEL        0xA4

typedef struct _NI_MOUSE
{
    NI_CONVERTER Converter;
    NI_MANIP Manip;
    NI_INERTIA Inertia;
    NI_WHEEL Wheel;
    UINT32 PointerId;
    ULONG Mode;
    ULONG State;
    ULONG Stroke;
    LONG DownX;
    LONG DownY;
    ULONG DownTime;
    LONG LastClickX;
    LONG LastClickY;
    ULONG LastClickTime;
    BOOLEAN PreviousWasTap;
    BOOLEAN ManipReported;
} NI_MOUSE, *PNI_MOUSE;

/** @brief One queued pen recognizer event. */
typedef struct _NI_PEN_EVENT
{
    ULONG Event;
    POINT Point;
} NI_PEN_EVENT;

#define NI_PEN_QUEUE             3

typedef struct _NI_PEN
{
    NI_CONVERTER Converter;
    NI_MANIP Manip;
    NI_INERTIA Inertia;
    NI_TAPS Taps;
    UINT32 PointerId;
    BOOLEAN InInertia;
    UCHAR State;
    UCHAR Mode;
    BOOLEAN Barrel;
    BOOLEAN FlicksBlocked;
    BOOLEAN SlopCentered;
    BOOLEAN AnchorMoved;
    POINT Down;
    POINT Current;
    POINT Previous;
    POINT TapPoint;
    POINT Anchor;
    RECT Slop;
    ULONG StateTime;
    LONG Path;
    NI_PEN_EVENT Queue[NI_PEN_QUEUE];
    ULONG QueueCount;
    ULONG QueueHead;
} NI_PEN, *PNI_PEN;

typedef struct _NI_TOUCH_CONTACT
{
    UINT32 Id;
    LONG DownX;
    LONG DownY;
    ULONG DownTime;
    LONG X;
    LONG Y;
} NI_TOUCH_CONTACT;

/** @brief Thumb flick detection: scores a one finger stroke and boosts its release velocity. */
typedef struct _NI_THUMB
{
    BOOLEAN Enabled;
    ULONG Axis;
    ULONG Samples;
    FLOAT Score;
    FLOAT AxisCosine;
    FLOAT PeakSpeed;
    POINT First;
    POINT Last;
    ULONG FirstTime;
    ULONG LastTime;
    ULONG DecayTime;
} NI_THUMB, *PNI_THUMB;

#define NI_THUMB_AXIS_NONE       0
#define NI_THUMB_AXIS_X          1
#define NI_THUMB_AXIS_Y          2

/** @brief Quick flick: a short stroke whose release velocity is rebuilt from its end points. */
typedef struct _NI_QUICK_FLICK
{
    BOOLEAN Active;
    BOOLEAN Primed;
    ULONG PreviousTime;
    POINT First;
    ULONG FirstTime;
    POINT Last;
    ULONG LastTime;
} NI_QUICK_FLICK, *PNI_QUICK_FLICK;

/** @brief Per axis panning smoother that hides uneven sample spacing. */
typedef struct _NI_SMOOTH_AXIS
{
    BOOLEAN Restart;
    ULONG LastTime;
    LONG Direction;
    ULONG IdleCount;
    FLOAT Output;
    FLOAT AverageSpeed;
    FLOAT Gain;
} NI_SMOOTH_AXIS, *PNI_SMOOTH_AXIS;

/** @brief Extrapolates the manipulation ahead of the last input for rendering. */
typedef struct _NI_PREDICTOR
{
    FLOAT VelocityX;
    FLOAT VelocityY;
    FLOAT AccelerationX;
    FLOAT AccelerationY;
    ULONG Elapsed;
    ULONG LastTime;
    ULONG Samples;
    BOOLEAN Coasting;
    FLOAT PreviousVelocityX;
    FLOAT PreviousVelocityY;
    FLOAT PreviousAccelerationX;
    FLOAT PreviousAccelerationY;
} NI_PREDICTOR, *PNI_PREDICTOR;

/** @brief Palm delay: holds back a starting manipulation for a short time. */
typedef struct _NI_DELAY
{
    BOOLEAN Active;
    BOOLEAN Started;
    BOOLEAN Released;
    BOOLEAN Withheld;
    ULONG StartTime;
} NI_DELAY, *PNI_DELAY;

/** @brief 3 tap recursive least squares filter in 32.32 fixed point. */
typedef struct _NI_RLS
{
    LONGLONG Input[3];
    LONGLONG Older[3];
    LONGLONG Weight[3];
    LONGLONG Gain[3];
    LONGLONG CovInput[3];
    LONGLONG Sensitivity[3];
    LONGLONG Cov[3][3];
    LONGLONG CovSensitivity[3][3];
    LONGLONG InverseDenominator;
    LONGLONG Estimate;
    LONGLONG Error;
    LONGLONG Forget;
    LONGLONG InverseForget;
    LONGLONG ForgetStart;
    LONGLONG ForgetLimit;
    LONGLONG Step;
    LONGLONG Seed;
} NI_RLS, *PNI_RLS;

/** @brief Per axis state of the touch position predictor. */
typedef struct _NI_PREDICT_AXIS
{
    NI_RLS Filter;
    LONGLONG Alpha;
    LONGLONG Smoothed;
    LONGLONG Speed;
    LONGLONG Acceleration;
    LONGLONG Peak;
    LONGLONG Last;
    LONGLONG Output;
    LONGLONG Offset;
} NI_PREDICT_AXIS, *PNI_PREDICT_AXIS;

/** @brief Running center of the points a finger reported while it rested. */
typedef struct _NI_PIVOT
{
    ULONG Count;
    LONG MaxX;
    LONG MinY;
    LONG MinX;
    LONG MaxY;
    ULONG SumX;
    ULONG SumY;
    BOOLEAN SumValid;
    LONG X;
    LONG Y;
} NI_PIVOT, *PNI_PIVOT;

/** @brief Start point of one of the two fingers a multiple finger gesture is measured from. */
typedef struct _NI_TOUCH_VECTOR
{
    BOOLEAN Valid;
    BOOLEAN Resting;
    UINT32 Id;
    LONG StartX;
    LONG StartY;
    NI_PIVOT Pivot;
} NI_TOUCH_VECTOR;

typedef struct _NI_TOUCH
{
    NI_CONVERTER Converter;
    NI_MANIP Manip;
    NI_INERTIA Inertia;
    NI_TAPS Taps;
    PNI_TOUCH_PARAMS Params;
    BOOLEAN Touchpad;
    NI_TOUCH_CONTACT Contacts[NI_MANIP_MAX_CONTACTS];
    ULONG ContactCount;
    ULONG PeakCount;
    UINT32 PrimaryId;
    ULONG PrimaryState;
    ULONG PrimaryFlags;
    BOOLEAN PrimaryHeld;
    LONG PointX;
    LONG PointY;
    ULONG Phase;
    BOOLEAN GestureMode;
    BOOLEAN InInertia;
    BOOLEAN MultiHoldSent;
    BOOLEAN TranslationLatched;
    BOOLEAN MultiMode;
    BOOLEAN MultiTapArmed;
    ULONG LatestCount;
    ULONG MultiHoldStart;
    LONG MultiX;
    LONG MultiY;
    ULONG FirstDownTime;
    FLOAT CrossThreshold[4];
    ULONG CrossPhase;
    FLOAT CrossOriginX;
    FLOAT CrossOriginY;
    FLOAT CrossJumpX;
    FLOAT CrossJumpY;
    FLOAT CrossDeadZone;
    BOOLEAN CrossEscaped;
    FLOAT CrossLatch;
    BOOLEAN CrossNegative;
    FLOAT CrossSide;
    LONG CrossStartX;
    LONG CrossStartY;
    NI_TOUCH_VECTOR Vector[2];
    BOOLEAN Promoted;
    BOOLEAN LiftCaptured;
    LONG LiftedX;
    LONG LiftedY;
    NI_PREDICT_AXIS Predict[2];
    BOOLEAN PredictRestart;
    NI_THUMB Thumb;
    NI_QUICK_FLICK QuickFlick;
    BOOLEAN SmoothArmed;
    NI_SMOOTH_AXIS Smooth[2];
    NI_PREDICTOR Predictor;
    NI_DELAY Delay;
    ULONG CurrentTime;
    ULONG PreviousTime;
    ULONG LiftTime;
} NI_TOUCH, *PNI_TOUCH;

typedef struct _NI_TRACKED
{
    UINT32 Id;
    ULONG Flags;
    LONG X;
    LONG Y;
} NI_TRACKED;

/** @brief The interaction engine: one recognizer per digitizer kind plus the output filters. */
typedef struct _NI_ENGINE
{
    NI_PARAMS Params;
    NI_KIND_CONFIG Config[NI_SLOT_COUNT];
    NI_KIND_CONFIG PendingConfig[NI_SLOT_COUNT];
    BOOLEAN ConfigPending;
    ULONG CurrentKind;
    ULONG LastKind;
    HANDLE CurrentDevice;
    NI_TRACKED Tracked[NI_MANIP_MAX_CONTACTS];
    ULONG TrackedCount;
    ULONG HoverCount;
    ULONG ContactCount;
    ULONG State;
    ULONG PreviousState;
    ULONG LastInputTime;
    BOOLEAN LastInputValid;
    ULONG LastTimerTime;
    BOOLEAN LastTimerValid;
    NI_OUTPUT Results[NI_MAX_RESULTS];
    ULONG ResultCount;
    NI_OUTPUT Pending;
    ULONG PendingState;
    MANIPULATION_TRANSFORM PreviousCumulative;
    BOOLEAN GroupOpen;
    BOOLEAN GroupInertia;
    BOOLEAN GroupForceClose;
    ULONG GroupSavedFlags;
    NI_INERTIA_REQUEST Inertia;
    FLOAT PivotX;
    FLOAT PivotY;
    FLOAT PivotRadius;
    LONG ScaleNum;
    LONG ScaleDen;
    NI_MOUSE Mouse;
    NI_PEN Pen;
    NI_TOUCH Touch;
    NI_TOUCH Touchpad;
    PVOID Sink;
} NI_ENGINE, *PNI_ENGINE;

/* params.c */
VOID
NiParamsInitialize(
    _Out_ PNI_PARAMS Params);

VOID
NiParamsReadSystem(
    _Inout_ PNI_PARAMS Params);

double
NiFrictionDeceleration(
    _In_ const NI_PARAMS *Params);

/* manip.c */
VOID
NiManipReset(
    _Out_ PNI_MANIP Manip,
    _In_ FLOAT StartThreshold,
    _In_ FLOAT MinRadius);

VOID
NiManipConfigure(
    _Inout_ PNI_MANIP Manip,
    _In_ ULONG Manipulation);

VOID
NiManipSetPivot(
    _Inout_ PNI_MANIP Manip,
    _In_ FLOAT X,
    _In_ FLOAT Y,
    _In_ FLOAT Radius);

BOOLEAN
NiManipContactDown(
    _Inout_ PNI_MANIP Manip,
    _In_ UINT32 Id,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ ULONG Time,
    _In_ BOOLEAN Allowed);

BOOLEAN
NiManipContactMove(
    _Inout_ PNI_MANIP Manip,
    _In_ UINT32 Id,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ ULONG Time,
    _In_ BOOLEAN Allowed);

BOOLEAN
NiManipContactUp(
    _Inout_ PNI_MANIP Manip,
    _In_ UINT32 Id,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ ULONG Time,
    _In_ BOOLEAN Allowed);

BOOLEAN
NiManipStop(
    _Inout_ PNI_MANIP Manip,
    _In_ ULONG Time);

BOOLEAN
NiManipInProgress(
    _In_ const NI_MANIP *Manip);

FLOAT
NiManipRadius(
    _In_ const NI_MANIP *Manip);

ULONG
NiManipOutputs(
    _In_ const NI_MANIP_RESULT *Result,
    _In_ BOOLEAN Inertia,
    _Out_writes_(2) PNI_OUTPUT Outputs);

BOOLEAN
NiInertiaStart(
    _Out_ PNI_INERTIA Inertia,
    _In_ const NI_MANIP_RESULT *Result,
    _In_ FLOAT Radius,
    _In_ ULONG Manipulation,
    _In_ const NI_INERTIA_REQUEST *Request,
    _In_ double TranslationDefault,
    _In_ ULONG Time);

BOOLEAN
NiInertiaTick(
    _Inout_ PNI_INERTIA Inertia,
    _In_ ULONG TimerTime,
    _Out_ PNI_MANIP_RESULT Result);

VOID
NiInertiaStop(
    _Inout_ PNI_INERTIA Inertia,
    _Out_ PNI_MANIP_RESULT Result);

VOID
NiInertiaRetarget(
    _Inout_ PNI_INERTIA Inertia,
    _In_ ULONG Dimension,
    _In_ FLOAT Parameter);

VOID
NiInertiaGetEnd(
    _In_ const NI_INERTIA *Inertia,
    _Out_opt_ MANIPULATION_TRANSFORM *Remaining,
    _Out_opt_ UINT32 *TranslationTime,
    _Out_opt_ UINT32 *RotationTime,
    _Out_opt_ UINT32 *ExpansionTime);

VOID
NiInertiaAlign(
    _Inout_ PNI_INERTIA Inertia,
    _In_ ULONG TimerTime);

HRESULT
NiWheelProcess(
    _Inout_ PNI_WHEEL Wheel,
    _In_ const NI_PARAMS *Params,
    _In_ ULONG Time,
    _In_ LONG Delta,
    _In_ ULONG Mode,
    _In_ ULONG Direction,
    _In_ BOOLEAN Horizontal);

HRESULT
NiWheelAdvance(
    _Inout_ PNI_WHEEL Wheel,
    _In_ ULONG Time);

HRESULT
NiWheelResult(
    _In_ const NI_WHEEL *Wheel,
    _In_ const NI_PARAMS *Params,
    _Out_ MANIPULATION_TRANSFORM *Transform,
    _Out_ MANIPULATION_VELOCITY *Velocity);

BOOLEAN
NiWheelRunning(
    _In_ const NI_WHEEL *Wheel);

/* engine.c */
VOID
NiEngineInitialize(
    _Out_ PNI_ENGINE Engine,
    _In_ PVOID Sink);

VOID
NiEngineReset(
    _Inout_ PNI_ENGINE Engine);

VOID
NiEngineResetInertiaRequest(
    _Inout_ PNI_ENGINE Engine);

HRESULT
NiEngineInput(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Kind,
    _In_ HANDLE Device,
    _In_ UINT32 PointerCount,
    _In_ UINT32 FrameCount,
    _In_reads_(PointerCount * FrameCount) const NI_INPUT *Inputs);

HRESULT
NiEngineTimer(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time);

HRESULT
NiEngineStop(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time);

HRESULT
NiEngineGetState(
    _In_ PNI_ENGINE Engine,
    _Out_ INTERACTION_STATE *State,
    _Out_ ULONG *Deadline);

BOOLEAN
NiEngineInInertia(
    _In_ PNI_ENGINE Engine);

PNI_INERTIA
NiEngineActiveInertia(
    _In_ PNI_ENGINE Engine);

VOID
NiEngineRetargetInertia(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Dimension);

VOID
NiEngineApplyPivot(
    _Inout_ PNI_ENGINE Engine);

VOID
NiEngineEmit(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_OUTPUT *Output);

VOID
NiEngineDrain(
    _Inout_ PNI_ENGINE Engine);

VOID
NiEngineFlush(
    _Inout_ PNI_ENGINE Engine);

VOID
NiEngineCloseGroup(
    _Inout_ PNI_ENGINE Engine);

ULONG
NiKindToSlot(
    _In_ ULONG Kind);

VOID
NiEngineApplyConfiguration(
    _Inout_ PNI_ENGINE Engine,
    _In_reads_(6) const ULONG *Enable);

VOID
NiEngineInertiaRequest(
    _In_ PNI_ENGINE Engine,
    _In_ const MANIPULATION_VELOCITY *Velocity,
    _Out_ NI_INERTIA_REQUEST *Request);

HRESULT
NiEngineGetInertiaEnd(
    _In_ PNI_ENGINE Engine,
    _Out_opt_ MANIPULATION_TRANSFORM *Remaining,
    _Out_opt_ UINT32 *TranslationTime,
    _Out_opt_ UINT32 *RotationTime,
    _Out_opt_ UINT32 *ExpansionTime);

HRESULT
NiEngineSetInertiaInitialTime(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time);

HRESULT
NiEngineOutputPrediction(
    _In_ PNI_ENGINE Engine,
    _In_ ULONG Ahead,
    _In_ ULONG Frame,
    _Out_ MANIPULATION_TRANSFORM *Transform);

LONG
NiScaleLength(
    _In_ const NI_ENGINE *Engine,
    _In_ LONG Value);

FLOAT
NiScaleFactor(
    _In_ const NI_ENGINE *Engine);

/* predict.c */
VOID
NiPredictInit(
    _Inout_ PNI_TOUCH Touch,
    _In_ LONG X,
    _In_ LONG Y);

VOID
NiPredictPoint(
    _Inout_ PNI_TOUCH Touch,
    _In_ const NI_PARAMS *Params,
    _Inout_ LONG *X,
    _Inout_ LONG *Y);

/* gesture.c */
VOID
NiConverterInit(
    _Out_ PNI_CONVERTER Converter,
    _In_ PNI_ENGINE Engine,
    _In_ PNI_KIND_CONFIG Config);

VOID
NiConverterProcess(
    _Inout_ PNI_CONVERTER Converter,
    _In_ ULONG Event,
    _In_ LONG X,
    _In_ LONG Y);

VOID
NiConverterStop(
    _Inout_ PNI_CONVERTER Converter,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ BOOLEAN Cancel);

VOID
NiEmitManipulation(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_MANIP_RESULT *Result,
    _In_ BOOLEAN Inertia);

VOID
NiMouseReset(
    _Inout_ PNI_ENGINE Engine);

VOID
NiMouseDown(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input);

VOID
NiMouseMove(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input);

VOID
NiMouseUp(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input);

HRESULT
NiMouseWheel(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input);

VOID
NiMouseTimer(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time);

VOID
NiMouseStop(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time);

ULONG
NiMouseTimeToIdle(
    _In_ PNI_ENGINE Engine);

HRESULT
NiMouseSetWheelParameter(
    _Inout_ PNI_ENGINE Engine,
    _In_ MOUSE_WHEEL_PARAMETER Parameter,
    _In_ FLOAT Value);

HRESULT
NiMouseGetWheelParameter(
    _In_ PNI_ENGINE Engine,
    _In_ MOUSE_WHEEL_PARAMETER Parameter,
    _Out_ FLOAT *Value);

VOID
NiPenReset(
    _Inout_ PNI_ENGINE Engine);

VOID
NiPenDown(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input);

VOID
NiPenMove(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input);

VOID
NiPenUp(
    _Inout_ PNI_ENGINE Engine,
    _In_ const NI_INPUT *Input);

VOID
NiPenTimer(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time);

VOID
NiPenStop(
    _Inout_ PNI_ENGINE Engine,
    _In_ ULONG Time);

ULONG
NiPenTimeToIdle(
    _In_ PNI_ENGINE Engine);

VOID
NiTouchReset(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch);

VOID
NiTouchDown(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch,
    _In_ const NI_INPUT *Input);

VOID
NiTouchMove(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch,
    _In_ const NI_INPUT *Input);

VOID
NiTouchUp(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch,
    _In_ const NI_INPUT *Input);

VOID
NiTouchTimer(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch,
    _In_ ULONG Time);

VOID
NiTouchStop(
    _Inout_ PNI_ENGINE Engine,
    _Inout_ PNI_TOUCH Touch,
    _In_ ULONG Time);

ULONG
NiTouchTimeToIdle(
    _In_ PNI_ENGINE Engine,
    _In_ PNI_TOUCH Touch);

HRESULT
NiTouchSetCrossSlide(
    _Inout_ PNI_TOUCH Touch,
    _In_reads_(4) const FLOAT *Thresholds);

VOID
NiTouchPredict(
    _In_ PNI_TOUCH Touch,
    _In_ ULONG Ahead,
    _In_ ULONG Frame,
    _Out_ MANIPULATION_TRANSFORM *Transform);

/* context.c */
VOID
NiContextOutput(
    _In_ PVOID Sink,
    _In_ const NI_OUTPUT *Output);

BOOLEAN
NiContextHasInput(
    _In_ PVOID Sink);

VOID
NiContextInertiaSetup(
    _In_ PVOID Sink,
    _In_ const MANIPULATION_VELOCITY *Velocity,
    _Inout_ NI_INERTIA_REQUEST *Request);
