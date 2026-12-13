/*
 * PROJECT:     ReactOS Win32 subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Public pointer input layouts shared by user32 and win32k
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* ReactOS builds for an older WINVER than the pointer API, so the public layouts are spelled out here */
#if (WINVER < 0x0602)

typedef DWORD POINTER_INPUT_TYPE;
#define PT_POINTER                          1
#define PT_TOUCH                            2
#define PT_PEN                              3
#define PT_MOUSE                            4
#define PT_TOUCHPAD                         5

typedef UINT32 POINTER_FLAGS;
#define POINTER_FLAG_NONE                   0x00000000
#define POINTER_FLAG_NEW                    0x00000001
#define POINTER_FLAG_INRANGE                0x00000002
#define POINTER_FLAG_INCONTACT              0x00000004
#define POINTER_FLAG_FIRSTBUTTON            0x00000010
#define POINTER_FLAG_SECONDBUTTON           0x00000020
#define POINTER_FLAG_THIRDBUTTON            0x00000040
#define POINTER_FLAG_FOURTHBUTTON           0x00000080
#define POINTER_FLAG_FIFTHBUTTON            0x00000100
#define POINTER_FLAG_PRIMARY                0x00002000
#define POINTER_FLAG_CONFIDENCE             0x00004000
#define POINTER_FLAG_CANCELED               0x00008000
#define POINTER_FLAG_DOWN                   0x00010000
#define POINTER_FLAG_UPDATE                 0x00020000
#define POINTER_FLAG_UP                     0x00040000
#define POINTER_FLAG_WHEEL                  0x00080000
#define POINTER_FLAG_HWHEEL                 0x00100000
#define POINTER_FLAG_CAPTURECHANGED         0x00200000
#define POINTER_FLAG_HASTRANSFORM           0x00400000

typedef DWORD POINTER_BUTTON_CHANGE_TYPE;
#define POINTER_CHANGE_NONE                 0
#define POINTER_CHANGE_FIRSTBUTTON_DOWN     1
#define POINTER_CHANGE_FIRSTBUTTON_UP       2
#define POINTER_CHANGE_SECONDBUTTON_DOWN    3
#define POINTER_CHANGE_SECONDBUTTON_UP      4
#define POINTER_CHANGE_THIRDBUTTON_DOWN     5
#define POINTER_CHANGE_THIRDBUTTON_UP       6
#define POINTER_CHANGE_FOURTHBUTTON_DOWN    7
#define POINTER_CHANGE_FOURTHBUTTON_UP      8
#define POINTER_CHANGE_FIFTHBUTTON_DOWN     9
#define POINTER_CHANGE_FIFTHBUTTON_UP       10

typedef struct tagPOINTER_INFO
{
    POINTER_INPUT_TYPE pointerType;
    UINT32 pointerId;
    UINT32 frameId;
    POINTER_FLAGS pointerFlags;
    HANDLE sourceDevice;
    HWND hwndTarget;
    POINT ptPixelLocation;
    POINT ptHimetricLocation;
    POINT ptPixelLocationRaw;
    POINT ptHimetricLocationRaw;
    DWORD dwTime;
    UINT32 historyCount;
    INT32 InputData;
    DWORD dwKeyStates;
    UINT64 PerformanceCount;
    POINTER_BUTTON_CHANGE_TYPE ButtonChangeType;
} POINTER_INFO;

typedef UINT32 TOUCH_FLAGS;
#define TOUCH_FLAG_NONE                     0x00000000

typedef UINT32 TOUCH_MASK;
#define TOUCH_MASK_NONE                     0x00000000
#define TOUCH_MASK_CONTACTAREA              0x00000001
#define TOUCH_MASK_ORIENTATION              0x00000002
#define TOUCH_MASK_PRESSURE                 0x00000004

typedef struct tagPOINTER_TOUCH_INFO
{
    POINTER_INFO pointerInfo;
    TOUCH_FLAGS touchFlags;
    TOUCH_MASK touchMask;
    RECT rcContact;
    RECT rcContactRaw;
    UINT32 orientation;
    UINT32 pressure;
} POINTER_TOUCH_INFO;

typedef UINT32 PEN_FLAGS;
#define PEN_FLAG_NONE                       0x00000000
#define PEN_FLAG_BARREL                     0x00000001
#define PEN_FLAG_INVERTED                   0x00000002
#define PEN_FLAG_ERASER                     0x00000004

typedef UINT32 PEN_MASK;
#define PEN_MASK_NONE                       0x00000000
#define PEN_MASK_PRESSURE                   0x00000001
#define PEN_MASK_ROTATION                   0x00000002
#define PEN_MASK_TILT_X                     0x00000004
#define PEN_MASK_TILT_Y                     0x00000008

typedef struct tagPOINTER_PEN_INFO
{
    POINTER_INFO pointerInfo;
    PEN_FLAGS penFlags;
    PEN_MASK penMask;
    UINT32 pressure;
    UINT32 rotation;
    INT32 tiltX;
    INT32 tiltY;
} POINTER_PEN_INFO;

typedef struct tagPOINTER_TYPE_INFO
{
    POINTER_INPUT_TYPE type;
    union
    {
        POINTER_TOUCH_INFO touchInfo;
        POINTER_PEN_INFO penInfo;
    } DUMMYUNIONNAME;
} POINTER_TYPE_INFO;

typedef DWORD POINTER_DEVICE_TYPE;
#define POINTER_DEVICE_TYPE_INTEGRATED_PEN  1
#define POINTER_DEVICE_TYPE_EXTERNAL_PEN    2
#define POINTER_DEVICE_TYPE_TOUCH           3
#define POINTER_DEVICE_TYPE_TOUCH_PAD       4

#define POINTER_DEVICE_PRODUCT_STRING_MAX   520

typedef struct tagPOINTER_DEVICE_INFO
{
    DWORD displayOrientation;
    HANDLE device;
    POINTER_DEVICE_TYPE pointerDeviceType;
    HMONITOR monitor;
    ULONG startingCursorId;
    USHORT maxActiveContacts;
    WCHAR productString[POINTER_DEVICE_PRODUCT_STRING_MAX];
} POINTER_DEVICE_INFO;

typedef struct tagPOINTER_DEVICE_PROPERTY
{
    INT32 logicalMin;
    INT32 logicalMax;
    INT32 physicalMin;
    INT32 physicalMax;
    UINT32 unit;
    UINT32 unitExponent;
    USHORT usagePageId;
    USHORT usageId;
} POINTER_DEVICE_PROPERTY, *PPOINTER_DEVICE_PROPERTY;

typedef DWORD POINTER_DEVICE_CURSOR_TYPE;
#define POINTER_DEVICE_CURSOR_TYPE_UNKNOWN  0
#define POINTER_DEVICE_CURSOR_TYPE_TIP      1
#define POINTER_DEVICE_CURSOR_TYPE_ERASER   2

typedef struct tagPOINTER_DEVICE_CURSOR_INFO
{
    UINT32 cursorId;
    POINTER_DEVICE_CURSOR_TYPE cursor;
} POINTER_DEVICE_CURSOR_INFO;

typedef struct tagINPUT_TRANSFORM
{
    float m[4][4];
} INPUT_TRANSFORM;

typedef struct tagTOUCH_HIT_TESTING_PROXIMITY_EVALUATION
{
    UINT16 score;
    POINT adjustedPoint;
} TOUCH_HIT_TESTING_PROXIMITY_EVALUATION, *PTOUCH_HIT_TESTING_PROXIMITY_EVALUATION;

typedef struct tagTOUCH_HIT_TESTING_INPUT
{
    UINT32 pointerId;
    POINT point;
    RECT boundingBox;
    RECT nonOccludedBoundingBox;
    UINT32 orientation;
} TOUCH_HIT_TESTING_INPUT, *PTOUCH_HIT_TESTING_INPUT;

#define TOUCH_HIT_TESTING_PROXIMITY_CLOSEST 0x0
#define TOUCH_HIT_TESTING_PROXIMITY_FARTHEST 0xFFF

#define MAX_TOUCH_COUNT                     256
#define TOUCH_FEEDBACK_DEFAULT              0x1
#define TOUCH_FEEDBACK_INDIRECT             0x2
#define TOUCH_FEEDBACK_NONE                 0x3

#define PDC_ARRIVAL                         0x001
#define PDC_REMOVAL                         0x002
#define PDC_ORIENTATION_0                   0x004
#define PDC_MODE_DEFAULT                    0x040

#endif /* WINVER < 0x0602 */

/* EOF */
