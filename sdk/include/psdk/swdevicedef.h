/*
 * swdevicedef.h
 *
 * This file is part of the ReactOS PSDK package.
 *
 * THIS SOFTWARE IS NOT COPYRIGHTED
 *
 * This source code is offered for use in the public domain. You may
 * use, modify or distribute it freely.
 *
 * This code is distributed in the hope that it will be useful but
 * WITHOUT ANY WARRANTY. ALL WARRANTIES, EXPRESS OR IMPLIED ARE HEREBY
 * DISCLAIMED. This includes but is not limited to warranties of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 */

#ifndef _SWDEVICEDEF_H_
#define _SWDEVICEDEF_H_

typedef enum _SW_DEVICE_CAPABILITIES {
  SWDeviceCapabilitiesNone           = 0x00000000,
  SWDeviceCapabilitiesRemovable      = 0x00000001,
  SWDeviceCapabilitiesSilentInstall  = 0x00000002,
  SWDeviceCapabilitiesNoDisplayInUI  = 0x00000004,
  SWDeviceCapabilitiesDriverRequired = 0x00000008
} SW_DEVICE_CAPABILITIES, *PSW_DEVICE_CAPABILITIES;

typedef struct _SW_DEVICE_CREATE_INFO {
  ULONG cbSize;
  PCWSTR pszInstanceId;
  PCZZWSTR pszzHardwareIds;
  PCZZWSTR pszzCompatibleIds;
  const GUID *pContainerId;
  ULONG CapabilityFlags;
  PCWSTR pszDeviceDescription;
  PCWSTR pszDeviceLocation;
  const SECURITY_DESCRIPTOR *pSecurityDescriptor;
} SW_DEVICE_CREATE_INFO, *PSW_DEVICE_CREATE_INFO;

typedef enum _SW_DEVICE_LIFETIME {
  SWDeviceLifetimeHandle,
  SWDeviceLifetimeParentPresent,
  SWDeviceLifetimeMax
} SW_DEVICE_LIFETIME, *PSW_DEVICE_LIFETIME;

#define SW_DEVICE_MAX_INSTANCE_ID_LENGTH 200

#endif /* _SWDEVICEDEF_H_ */
