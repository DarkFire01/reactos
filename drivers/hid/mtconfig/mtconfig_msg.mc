;/*
; * PROJECT:     ReactOS HID Stack
; * LICENSE:     MIT (https://spdx.org/licenses/MIT)
; * PURPOSE:     Multi-touch configuration driver events
; * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
; */

MessageIdTypedef=NTSTATUS

SeverityNames=(Success=0x0:MTCONFIG_SEVERITY_SUCCESS
               Informational=0x1:MTCONFIG_SEVERITY_INFORMATIONAL
               Warning=0x2:MTCONFIG_SEVERITY_WARNING
               Error=0x3:MTCONFIG_SEVERITY_ERROR
              )

FacilityNames=(Driver=0x5:MTCONFIG_FACILITY_DRIVER
              )

LanguageNames=(English=0x409:MSG00409
              )

MessageId=0x0001
Severity=Error
Facility=Driver
SymbolicName=MTCONFIG_INPUT_MODE_FAILED
Language=English
An attempt to configure the input mode of a multitouch device failed.
.
