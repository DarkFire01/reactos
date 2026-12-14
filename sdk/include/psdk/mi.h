/*
 * PROJECT:     ReactOS SDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Management Infrastructure (MI) client API
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#ifndef _MI_h
#define _MI_h

#include <sal.h>
#include <stddef.h>

#pragma pack(push, 8)

#ifdef __cplusplus
extern "C" {
#endif

#ifndef MI_CHAR_TYPE
#define MI_CHAR_TYPE 2
#endif

#if (MI_CHAR_TYPE == 2)
#define MI_USE_WCHAR
#endif

#ifndef MI_CONST
#define MI_CONST const
#endif

#define MI_MAJOR   ((MI_Uint32)1)
#define MI_MINOR   ((MI_Uint32)0)
#define MI_REVISON ((MI_Uint32)0)
#define MI_MAKE_VERSION(MAJ, MIN, REV) ((MAJ << 16) | (MIN << 8) | REV)
#define MI_VERSION MI_MAKE_VERSION(MI_MAJOR, MI_MINOR, MI_REVISON)

#define MI_EXPORT    __declspec(dllexport)
#define MI_MAIN_CALL __cdecl
#define MI_CALL      __stdcall
#define MI_INLINE    static __inline
#define MI_UNREFERENCED_PARAMETER(P) (P)

#ifdef __cplusplus
#define MI_EXTERN_C extern "C"
#else
#define MI_EXTERN_C extern
#endif

#define MI_COUNT(X) (sizeof(X) / sizeof(X[0]))

#if (MI_CHAR_TYPE == 1)
#define MI_T(STR) STR
#else
#define MI_T(STR) L##STR
#endif

#define MI_LL(X)  X##i64
#define MI_ULL(X) X##ui64

/* Scalar types */

typedef unsigned char MI_Boolean;
typedef unsigned char MI_Uint8;
typedef signed char MI_Sint8;
typedef unsigned short MI_Uint16;
typedef signed short MI_Sint16;
typedef unsigned int MI_Uint32;
typedef signed int MI_Sint32;
typedef unsigned __int64 MI_Uint64;
typedef signed __int64 MI_Sint64;
typedef float MI_Real32;
typedef double MI_Real64;
typedef unsigned short MI_Char16;

#if (MI_CHAR_TYPE == 1)
typedef char MI_Char;
#else
typedef wchar_t MI_Char;
#endif

typedef MI_Char *MI_StringPtr;
typedef const MI_Char *MI_ConstStringPtr;

#define MI_TRUE  ((MI_Boolean)1)
#define MI_FALSE ((MI_Boolean)0)

/* Forward declarations */

typedef struct _MI_Server MI_Server;
typedef struct _MI_Context MI_Context;
typedef struct _MI_ClassDecl MI_ClassDecl;
typedef struct _MI_Instance MI_Instance;
typedef struct _MI_Filter MI_Filter;
typedef struct _MI_PropertySet MI_PropertySet;
typedef struct _MI_Qualifier MI_Qualifier;
typedef struct _MI_Session MI_Session;
typedef struct _MI_ServerFT MI_ServerFT;
typedef struct _MI_ProviderFT MI_ProviderFT;
typedef struct _MI_PropertySetFT MI_PropertySetFT;
typedef struct _MI_InstanceFT MI_InstanceFT;
typedef struct _MI_ContextFT MI_ContextFT;
typedef struct _MI_FilterFT MI_FilterFT;
typedef struct _MI_Class MI_Class;
typedef struct _MI_Module MI_Module;
typedef struct _MI_Module_Self MI_Module_Self;
typedef struct _MI_Application MI_Application;
typedef struct _MI_Operation MI_Operation;
typedef struct _MI_HostedProvider MI_HostedProvider;
typedef struct _MI_DestinationOptions MI_DestinationOptions;
typedef struct _MI_OperationOptions MI_OperationOptions;
typedef struct _MI_SubscriptionDeliveryOptions MI_SubscriptionDeliveryOptions;
typedef struct _MI_Serializer MI_Serializer;
typedef struct _MI_Deserializer MI_Deserializer;
typedef struct _MI_QualifierSet MI_QualifierSet;
typedef struct _MI_ParameterSet MI_ParameterSet;

/* Enumerations */

typedef enum _MI_Result
{
    MI_RESULT_OK = 0,
    MI_RESULT_FAILED = 1,
    MI_RESULT_ACCESS_DENIED = 2,
    MI_RESULT_INVALID_NAMESPACE = 3,
    MI_RESULT_INVALID_PARAMETER = 4,
    MI_RESULT_INVALID_CLASS = 5,
    MI_RESULT_NOT_FOUND = 6,
    MI_RESULT_NOT_SUPPORTED = 7,
    MI_RESULT_CLASS_HAS_CHILDREN = 8,
    MI_RESULT_CLASS_HAS_INSTANCES = 9,
    MI_RESULT_INVALID_SUPERCLASS = 10,
    MI_RESULT_ALREADY_EXISTS = 11,
    MI_RESULT_NO_SUCH_PROPERTY = 12,
    MI_RESULT_TYPE_MISMATCH = 13,
    MI_RESULT_QUERY_LANGUAGE_NOT_SUPPORTED = 14,
    MI_RESULT_INVALID_QUERY = 15,
    MI_RESULT_METHOD_NOT_AVAILABLE = 16,
    MI_RESULT_METHOD_NOT_FOUND = 17,
    MI_RESULT_NAMESPACE_NOT_EMPTY = 20,
    MI_RESULT_INVALID_ENUMERATION_CONTEXT = 21,
    MI_RESULT_INVALID_OPERATION_TIMEOUT = 22,
    MI_RESULT_PULL_HAS_BEEN_ABANDONED = 23,
    MI_RESULT_PULL_CANNOT_BE_ABANDONED = 24,
    MI_RESULT_FILTERED_ENUMERATION_NOT_SUPPORTED = 25,
    MI_RESULT_CONTINUATION_ON_ERROR_NOT_SUPPORTED = 26,
    MI_RESULT_SERVER_LIMITS_EXCEEDED = 27,
    MI_RESULT_SERVER_IS_SHUTTING_DOWN = 28
} MI_Result;

typedef enum _MI_ErrorCategory
{
    MI_ERRORCATEGORY_NOT_SPECIFIED = 0,
    MI_ERRORCATEGORY_OPEN_ERROR = 1,
    MI_ERRORCATEGORY_CLOS_EERROR = 2,
    MI_ERRORCATEGORY_DEVICE_ERROR = 3,
    MI_ERRORCATEGORY_DEADLOCK_DETECTED = 4,
    MI_ERRORCATEGORY_INVALID_ARGUMENT = 5,
    MI_ERRORCATEGORY_INVALID_DATA = 6,
    MI_ERRORCATEGORY_INVALID_OPERATION = 7,
    MI_ERRORCATEGORY_INVALID_RESULT = 8,
    MI_ERRORCATEGORY_INVALID_TYPE = 9,
    MI_ERRORCATEGORY_METADATA_ERROR = 10,
    MI_ERRORCATEGORY_NOT_IMPLEMENTED = 11,
    MI_ERRORCATEGORY_NOT_INSTALLED = 12,
    MI_ERRORCATEGORY_OBJECT_NOT_FOUND = 13,
    MI_ERRORCATEGORY_OPERATION_STOPPED = 14,
    MI_ERRORCATEGORY_OPERATION_TIMEOUT = 15,
    MI_ERRORCATEGORY_SYNTAX_ERROR = 16,
    MI_ERRORCATEGORY_PARSER_ERROR = 17,
    MI_ERRORCATEGORY_ACCESS_DENIED = 18,
    MI_ERRORCATEGORY_RESOURCE_BUSY = 19,
    MI_ERRORCATEGORY_RESOURCE_EXISTS = 20,
    MI_ERRORCATEGORY_RESOURCE_UNAVAILABLE = 21,
    MI_ERRORCATEGORY_READ_ERROR = 22,
    MI_ERRORCATEGORY_WRITE_ERROR = 23,
    MI_ERRORCATEGORY_FROM_STDERR = 24,
    MI_ERRORCATEGORY_SECURITY_ERROR = 25,
    MI_ERRORCATEGORY_PROTOCOL_ERROR = 26,
    MI_ERRORCATEGORY_CONNECTION_ERROR = 27,
    MI_ERRORCATEGORY_AUTHENTICATION_ERROR = 28,
    MI_ERRORCATEGORY_LIMITS_EXCEEDED = 29,
    MI_ERRORCATEGORY_QUOTA_EXCEEDED = 30,
    MI_ERRORCATEGORY_NOT_ENABLED = 31
} MI_ErrorCategory;

typedef enum _MI_PromptType
{
    MI_PROMPTTYPE_NORMAL,
    MI_PROMPTTYPE_CRITICAL
} MI_PromptType;

typedef enum _MI_CallbackMode
{
    MI_CALLBACKMODE_REPORT,
    MI_CALLBACKMODE_INQUIRE,
    MI_CALLBACKMODE_IGNORE
} MI_CallbackMode;

typedef enum _MI_ProviderArchitecture
{
    MI_PROVIDER_ARCHITECTURE_32BIT,
    MI_PROVIDER_ARCHITECTURE_64BIT
} MI_ProviderArchitecture;

typedef enum _MI_Type
{
    MI_BOOLEAN = 0,
    MI_UINT8 = 1,
    MI_SINT8 = 2,
    MI_UINT16 = 3,
    MI_SINT16 = 4,
    MI_UINT32 = 5,
    MI_SINT32 = 6,
    MI_UINT64 = 7,
    MI_SINT64 = 8,
    MI_REAL32 = 9,
    MI_REAL64 = 10,
    MI_CHAR16 = 11,
    MI_DATETIME = 12,
    MI_STRING = 13,
    MI_REFERENCE = 14,
    MI_INSTANCE = 15,
    MI_BOOLEANA = 16,
    MI_UINT8A = 17,
    MI_SINT8A = 18,
    MI_UINT16A = 19,
    MI_SINT16A = 20,
    MI_UINT32A = 21,
    MI_SINT32A = 22,
    MI_UINT64A = 23,
    MI_SINT64A = 24,
    MI_REAL32A = 25,
    MI_REAL64A = 26,
    MI_CHAR16A = 27,
    MI_DATETIMEA = 28,
    MI_STRINGA = 29,
    MI_REFERENCEA = 30,
    MI_INSTANCEA = 31,
    MI_ARRAY = 16
} MI_Type;

typedef enum _MI_LocaleType
{
    MI_LOCALE_TYPE_REQUESTED_UI,
    MI_LOCALE_TYPE_REQUESTED_DATA,
    MI_LOCALE_TYPE_CLOSEST_UI,
    MI_LOCALE_TYPE_CLOSEST_DATA
} MI_LocaleType;

typedef enum _MI_CancellationReason
{
    MI_REASON_NONE,
    MI_REASON_TIMEOUT,
    MI_REASON_SHUTDOWN,
    MI_REASON_SERVICESTOP
} MI_CancellationReason;

#define MI_CancelationReason  MI_CancellationReason
#define _MI_CancelationReason _MI_CancellationReason

typedef enum _MI_OperationCallback_ResponseType
{
    MI_OperationCallback_ResponseType_No,
    MI_OperationCallback_ResponseType_Yes,
    MI_OperationCallback_ResponseType_NoToAll,
    MI_OperationCallback_ResponseType_YesToAll
} MI_OperationCallback_ResponseType;

typedef enum _MI_SubscriptionDeliveryType
{
    MI_SubscriptionDeliveryType_Pull = 1,
    MI_SubscriptionDeliveryType_Push = 2
} MI_SubscriptionDeliveryType;

typedef enum _MI_DestinationOptions_ImpersonationType
{
    MI_DestinationOptions_ImpersonationType_Default = 0,
    MI_DestinationOptions_ImpersonationType_None = 1,
    MI_DestinationOptions_ImpersonationType_Identify = 2,
    MI_DestinationOptions_ImpersonationType_Impersonate = 3,
    MI_DestinationOptions_ImpersonationType_Delegate = 4
} MI_DestinationOptions_ImpersonationType;

/* Flags */

#define MI_FLAG_CLASS           (1 << 0)
#define MI_FLAG_METHOD          (1 << 1)
#define MI_FLAG_PROPERTY        (1 << 2)
#define MI_FLAG_PARAMETER       (1 << 3)
#define MI_FLAG_ASSOCIATION     (1 << 4)
#define MI_FLAG_INDICATION      (1 << 5)
#define MI_FLAG_REFERENCE       (1 << 6)
#define MI_FLAG_ANY             (1 | 2 | 4 | 8 | 16 | 32 | 64)
#define MI_FLAG_ENABLEOVERRIDE  (1 << 7)
#define MI_FLAG_DISABLEOVERRIDE (1 << 8)
#define MI_FLAG_RESTRICTED      (1 << 9)
#define MI_FLAG_TOSUBCLASS      (1 << 10)
#define MI_FLAG_TRANSLATABLE    (1 << 11)
#define MI_FLAG_KEY             (1 << 12)
#define MI_FLAG_IN              (1 << 13)
#define MI_FLAG_OUT             (1 << 14)
#define MI_FLAG_REQUIRED        (1 << 15)
#define MI_FLAG_STATIC          (1 << 16)
#define MI_FLAG_ABSTRACT        (1 << 17)
#define MI_FLAG_TERMINAL        (1 << 18)
#define MI_FLAG_EXPENSIVE       (1 << 19)
#define MI_FLAG_STREAM          (1 << 20)
#define MI_FLAG_READONLY        (1 << 21)
#define MI_FLAG_EXTENDED        (1 << 12)
#define MI_FLAG_NOT_MODIFIED    (1 << 25)
#define MI_FLAG_VERSION         (1 << 26 | 1 << 27 | 1 << 28)
#define MI_FLAG_NULL            (1 << 29)
#define MI_FLAG_BORROW          (1 << 30)
#define MI_FLAG_ADOPT           ((MI_Uint32)(1u << 31))

#define MI_OPERATIONFLAGS_MANUAL_ACK_RESULTS                0x0001
#define MI_OPERATIONFLAGS_NO_RTTI                           0x0400
#define MI_OPERATIONFLAGS_BASIC_RTTI                        0x0002
#define MI_OPERATIONFLAGS_STANDARD_RTTI                     0x0800
#define MI_OPERATIONFLAGS_FULL_RTTI                         0x0004
#define MI_OPERATIONFLAGS_DEFAULT_RTTI                      0
#define MI_OPERATIONFLAGS_LOCALIZED_QUALIFIERS              0x0008
#define MI_OPERATIONFLAGS_EXPENSIVE_PROPERTIES              0x0040
#define MI_OPERATIONFLAGS_POLYMORPHISM_SHALLOW              0x0080
#define MI_OPERATIONFLAGS_POLYMORPHISM_DEEP_BASE_PROPS_ONLY 0x0180
#define MI_OPERATIONFLAGS_REPORT_OPERATION_STARTED          0x0200

#define MI_MODULE_FLAG_STANDARD_QUALIFIERS (1 << 0)
#define MI_MODULE_FLAG_DESCRIPTIONS        (1 << 1)
#define MI_MODULE_FLAG_VALUES              (1 << 2)
#define MI_MODULE_FLAG_MAPPING_STRINGS     (1 << 3)
#define MI_MODULE_FLAG_BOOLEANS            (1 << 4)
#define MI_MODULE_FLAG_CPLUSPLUS           (1 << 5)
#define MI_MODULE_FLAG_LOCALIZED           (1 << 6)
#define MI_MODULE_FLAG_FILTER_SUPPORT      (1 << 7)

#define MI_MAX_LOCALE_SIZE 128

#define MI_WRITEMESSAGE_CHANNEL_WARNING 0
#define MI_WRITEMESSAGE_CHANNEL_VERBOSE 1
#define MI_WRITEMESSAGE_CHANNEL_DEBUG   2

#define MI_RESULT_TYPE_MI      MI_T("MI")
#define MI_RESULT_TYPE_HRESULT MI_T("HRESULT")
#define MI_RESULT_TYPE_WIN32   MI_T("WIN32")
#define MI_RESULT_TYPE_ERRNO   MI_T("ERRNO")

#define MI_AUTH_TYPE_DEFAULT         MI_T("Default")
#define MI_AUTH_TYPE_NONE            MI_T("None")
#define MI_AUTH_TYPE_DIGEST          MI_T("Digest")
#define MI_AUTH_TYPE_NEGO_WITH_CREDS MI_T("NegoWithCreds")
#define MI_AUTH_TYPE_NEGO_NO_CREDS   MI_T("NegoNoCreds")
#define MI_AUTH_TYPE_BASIC           MI_T("Basic")
#define MI_AUTH_TYPE_KERBEROS        MI_T("Kerberos")
#define MI_AUTH_TYPE_CLIENT_CERTS    MI_T("ClientCerts")
#define MI_AUTH_TYPE_NTLM            MI_T("Ntlmdomain")
#define MI_AUTH_TYPE_CREDSSP         MI_T("CredSSP")
#define MI_AUTH_TYPE_ISSUER_CERT     MI_T("IssuerCert")

#define MI_DESTINATIONOPTIONS_PACKET_ENCODING_DEFAULT MI_T("default")
#define MI_DESTINATIONOPTIONS_PACKET_ENCODING_UTF8    MI_T("UTF8")
#define MI_DESTINATIONOPTIONS_PACKET_ENCODING_UTF16   MI_T("UTF16")
#define MI_DESTINATIONOPTIONS_TRANSPORT_HTTP          MI_T("HTTP")
#define MI_DESTINATIONOPTIONS_TRANPSORT_HTTPS         MI_T("HTTPS")
#define MI_DESTINATIONOPTIONS_PROXY_TYPE_IE           MI_T("IE")
#define MI_DESTINATIONOPTIONS_PROXY_TYPE_WINHTTP      MI_T("WinHTTP")
#define MI_DESTINATIONOPTIONS_PROXY_TYPE_AUTO         MI_T("Auto")
#define MI_DESTINATIONOPTIONS_PROXY_TYPE_NONE         MI_T("None")

#define MI_SUBSCRIBE_BOOKMARK_OLDEST L"MI_SUBSCRIBE_BOOKMARK_OLDEST"
#define MI_SUBSCRIBE_BOOKMARK_NEWEST L"MI_SUBSCRIBE_BOOKMARK_NEWEST"

#define MI_SERIALIZER_FLAGS_CLASS_DEEP         1
#define MI_SERIALIZER_FLAGS_INSTANCE_WITH_CLASS 1

/* Date and time */

typedef struct _MI_Timestamp
{
    MI_Uint32 year;
    MI_Uint32 month;
    MI_Uint32 day;
    MI_Uint32 hour;
    MI_Uint32 minute;
    MI_Uint32 second;
    MI_Uint32 microseconds;
    MI_Sint32 utc;
} MI_Timestamp;

typedef struct _MI_Interval
{
    MI_Uint32 days;
    MI_Uint32 hours;
    MI_Uint32 minutes;
    MI_Uint32 seconds;
    MI_Uint32 microseconds;
    MI_Uint32 __padding1;
    MI_Uint32 __padding2;
    MI_Uint32 __padding3;
} MI_Interval;

typedef struct _MI_Datetime
{
    MI_Uint32 isTimestamp;
    union
    {
        MI_Timestamp timestamp;
        MI_Interval interval;
    } u;
} MI_Datetime;

/* Arrays */

#define MI_DECLARE_ARRAY_PAIR(Name, Elem) \
    typedef struct _MI_##Name##A { Elem *data; MI_Uint32 size; } MI_##Name##A; \
    typedef struct _MI_Const##Name##A { MI_CONST Elem *data; MI_Uint32 size; } MI_Const##Name##A;

MI_DECLARE_ARRAY_PAIR(Boolean, MI_Boolean)
MI_DECLARE_ARRAY_PAIR(Uint8, MI_Uint8)
MI_DECLARE_ARRAY_PAIR(Sint8, MI_Sint8)
MI_DECLARE_ARRAY_PAIR(Uint16, MI_Uint16)
MI_DECLARE_ARRAY_PAIR(Sint16, MI_Sint16)
MI_DECLARE_ARRAY_PAIR(Uint32, MI_Uint32)
MI_DECLARE_ARRAY_PAIR(Sint32, MI_Sint32)
MI_DECLARE_ARRAY_PAIR(Uint64, MI_Uint64)
MI_DECLARE_ARRAY_PAIR(Sint64, MI_Sint64)
MI_DECLARE_ARRAY_PAIR(Real32, MI_Real32)
MI_DECLARE_ARRAY_PAIR(Real64, MI_Real64)
MI_DECLARE_ARRAY_PAIR(Char16, MI_Char16)
MI_DECLARE_ARRAY_PAIR(Datetime, MI_Datetime)

#undef MI_DECLARE_ARRAY_PAIR

typedef struct _MI_StringA
{
    MI_Char **data;
    MI_Uint32 size;
} MI_StringA;

typedef struct _MI_ConstStringA
{
    MI_CONST MI_Char *MI_CONST *data;
    MI_Uint32 size;
} MI_ConstStringA;

typedef struct _MI_ReferenceA
{
    MI_Instance **data;
    MI_Uint32 size;
} MI_ReferenceA;

typedef struct _MI_ConstReferenceA
{
    MI_CONST MI_Instance *MI_CONST *data;
    MI_Uint32 size;
} MI_ConstReferenceA;

typedef struct _MI_InstanceA
{
    MI_Instance **data;
    MI_Uint32 size;
} MI_InstanceA;

typedef struct _MI_ConstInstanceA
{
    MI_CONST MI_Instance *MI_CONST *data;
    MI_Uint32 size;
} MI_ConstInstanceA;

typedef struct _MI_Array
{
    void *data;
    MI_Uint32 size;
} MI_Array;

typedef union _MI_Value
{
    MI_Boolean boolean;
    MI_Uint8 uint8;
    MI_Sint8 sint8;
    MI_Uint16 uint16;
    MI_Sint16 sint16;
    MI_Uint32 uint32;
    MI_Sint32 sint32;
    MI_Uint64 uint64;
    MI_Sint64 sint64;
    MI_Real32 real32;
    MI_Real64 real64;
    MI_Char16 char16;
    MI_Datetime datetime;
    MI_Char *string;
    MI_Instance *instance;
    MI_Instance *reference;
    MI_BooleanA booleana;
    MI_Uint8A uint8a;
    MI_Sint8A sint8a;
    MI_Uint16A uint16a;
    MI_Sint16A sint16a;
    MI_Uint32A uint32a;
    MI_Sint32A sint32a;
    MI_Uint64A uint64a;
    MI_Sint64A sint64a;
    MI_Real32A real32a;
    MI_Real64A real64a;
    MI_Char16A char16a;
    MI_DatetimeA datetimea;
    MI_StringA stringa;
    MI_ReferenceA referencea;
    MI_InstanceA instancea;
    MI_Array array;
} MI_Value;

/* Schema declarations */

struct _MI_Qualifier
{
    MI_CONST MI_Char *name;
    MI_Uint32 type;
    MI_Uint32 flavor;
    MI_CONST void *value;
};

typedef struct _MI_QualifierDecl
{
    MI_CONST MI_Char *name;
    MI_Uint32 type;
    MI_Uint32 scope;
    MI_Uint32 flavor;
    MI_Uint32 subscript;
    MI_CONST void *value;
} MI_QualifierDecl;

typedef struct _MI_FeatureDecl
{
    MI_Uint32 flags;
    MI_Uint32 code;
    MI_CONST MI_Char *name;
    MI_Qualifier MI_CONST *MI_CONST *qualifiers;
    MI_Uint32 numQualifiers;
} MI_FeatureDecl;

typedef struct _MI_PropertyDecl
{
    MI_Uint32 flags;
    MI_Uint32 code;
    MI_CONST MI_Char *name;
    MI_Qualifier MI_CONST *MI_CONST *qualifiers;
    MI_Uint32 numQualifiers;
    MI_Uint32 type;
    MI_CONST MI_Char *className;
    MI_Uint32 subscript;
    MI_Uint32 offset;
    MI_CONST MI_Char *origin;
    MI_CONST MI_Char *propagator;
    MI_CONST void *value;
} MI_PropertyDecl;

typedef struct _MI_ParameterDecl
{
    MI_Uint32 flags;
    MI_Uint32 code;
    MI_CONST MI_Char *name;
    MI_Qualifier MI_CONST *MI_CONST *qualifiers;
    MI_Uint32 numQualifiers;
    MI_Uint32 type;
    MI_CONST MI_Char *className;
    MI_Uint32 subscript;
    MI_Uint32 offset;
} MI_ParameterDecl;

typedef struct _MI_ObjectDecl
{
    MI_Uint32 flags;
    MI_Uint32 code;
    MI_CONST MI_Char *name;
    MI_Qualifier MI_CONST *MI_CONST *qualifiers;
    MI_Uint32 numQualifiers;
    MI_PropertyDecl MI_CONST *MI_CONST *properties;
    MI_Uint32 numProperties;
    MI_Uint32 size;
} MI_ObjectDecl;

typedef void (MI_CALL *MI_MethodDecl_Invoke)(
    _In_opt_ void *self,
    _In_ MI_Context *context,
    _In_opt_z_ const MI_Char *nameSpace,
    _In_opt_z_ const MI_Char *className,
    _In_z_ const MI_Char *methodName,
    _In_ const MI_Instance *instanceName,
    _In_opt_ const MI_Instance *parameters);

struct _MI_SchemaDecl;

typedef struct _MI_MethodDecl
{
    MI_Uint32 flags;
    MI_Uint32 code;
    MI_CONST MI_Char *name;
    MI_Qualifier MI_CONST *MI_CONST *qualifiers;
    MI_Uint32 numQualifiers;
    MI_ParameterDecl MI_CONST *MI_CONST *parameters;
    MI_Uint32 numParameters;
    MI_Uint32 size;
    MI_Uint32 returnType;
    MI_CONST MI_Char *origin;
    MI_CONST MI_Char *propagator;
    struct _MI_SchemaDecl MI_CONST *schema;
    MI_MethodDecl_Invoke function;
} MI_MethodDecl;

struct _MI_ClassDecl
{
    MI_Uint32 flags;
    MI_Uint32 code;
    MI_CONST MI_Char *name;
    MI_Qualifier MI_CONST *MI_CONST *qualifiers;
    MI_Uint32 numQualifiers;
    MI_PropertyDecl MI_CONST *MI_CONST *properties;
    MI_Uint32 numProperties;
    MI_Uint32 size;
    MI_CONST MI_Char *superClass;
    MI_ClassDecl MI_CONST *superClassDecl;
    MI_MethodDecl MI_CONST *MI_CONST *methods;
    MI_Uint32 numMethods;
    struct _MI_SchemaDecl MI_CONST *schema;
    MI_CONST MI_ProviderFT *providerFT;
    MI_Class *owningClass;
};

typedef struct _MI_SchemaDecl
{
    MI_QualifierDecl MI_CONST *MI_CONST *qualifierDecls;
    MI_Uint32 numQualifierDecls;
    MI_ClassDecl MI_CONST *MI_CONST *classDecls;
    MI_Uint32 numClassDecls;
} MI_SchemaDecl;

/* Instances */

struct _MI_InstanceFT
{
    MI_Result (MI_CALL *Clone)(
        _In_ const MI_Instance *self,
        _Outptr_ MI_Instance **newInstance);

    MI_Result (MI_CALL *Destruct)(
        _Inout_ MI_Instance *self);

    MI_Result (MI_CALL *Delete)(
        _Inout_ MI_Instance *self);

    MI_Result (MI_CALL *IsA)(
        _In_ const MI_Instance *self,
        _In_ const MI_ClassDecl *classDecl,
        _Out_ MI_Boolean *flag);

    MI_Result (MI_CALL *GetClassName)(
        _In_ const MI_Instance *self,
        _Outptr_result_maybenull_z_ const MI_Char **className);

    MI_Result (MI_CALL *SetNameSpace)(
        _Inout_ MI_Instance *self,
        _In_opt_z_ const MI_Char *nameSpace);

    MI_Result (MI_CALL *GetNameSpace)(
        _In_ const MI_Instance *self,
        _Outptr_result_maybenull_z_ const MI_Char **nameSpace);

    MI_Result (MI_CALL *GetElementCount)(
        _In_ const MI_Instance *self,
        _Out_ MI_Uint32 *count);

    MI_Result (MI_CALL *AddElement)(
        _Inout_ MI_Instance *self,
        _In_z_ const MI_Char *name,
        _In_opt_ const MI_Value *value,
        MI_Type type,
        MI_Uint32 flags);

    MI_Result (MI_CALL *SetElement)(
        _Inout_ MI_Instance *self,
        _In_z_ const MI_Char *name,
        _In_opt_ const MI_Value *value,
        MI_Type type,
        MI_Uint32 flags);

    MI_Result (MI_CALL *SetElementAt)(
        _Inout_ MI_Instance *self,
        MI_Uint32 index,
        _In_opt_ const MI_Value *value,
        MI_Type type,
        MI_Uint32 flags);

    MI_Result (MI_CALL *GetElement)(
        _In_ const MI_Instance *self,
        _In_z_ const MI_Char *name,
        _Out_opt_ MI_Value *value,
        _Out_opt_ MI_Type *type,
        _Out_opt_ MI_Uint32 *flags,
        _Out_opt_ MI_Uint32 *index);

    MI_Result (MI_CALL *GetElementAt)(
        _In_ const MI_Instance *self,
        MI_Uint32 index,
        _Outptr_result_z_ const MI_Char **name,
        _Out_opt_ MI_Value *value,
        _Out_opt_ MI_Type *type,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *ClearElement)(
        _Inout_ MI_Instance *self,
        _In_z_ const MI_Char *name);

    MI_Result (MI_CALL *ClearElementAt)(
        _Inout_ MI_Instance *self,
        MI_Uint32 index);

    MI_Result (MI_CALL *GetServerName)(
        _In_ const MI_Instance *self,
        _Outptr_result_maybenull_z_ const MI_Char **name);

    MI_Result (MI_CALL *SetServerName)(
        _Inout_ MI_Instance *self,
        _In_opt_z_ const MI_Char *name);

    MI_Result (MI_CALL *GetClass)(
        _In_ const MI_Instance *self,
        _Outptr_ MI_Class **instanceClass);
};

typedef struct _MI_InstanceExFT
{
    MI_InstanceFT parent;
    MI_Result (MI_CALL *Normalize)(
        _Inout_ MI_Instance **self);
} MI_InstanceExFT;

struct _MI_Instance
{
    const MI_InstanceFT *ft;
    const MI_ClassDecl *classDecl;
    const MI_Char *serverName;
    const MI_Char *nameSpace;
    ptrdiff_t reserved[4];
};

/* Provider side types, only what the client API references */

struct _MI_Filter
{
    const MI_FilterFT *ft;
    ptrdiff_t reserved[3];
};

struct _MI_PropertySet
{
    const MI_PropertySetFT *ft;
    ptrdiff_t reserved[3];
};

struct _MI_Context
{
    const MI_ContextFT *ft;
    ptrdiff_t reserved[3];
};

typedef MI_Module *(MI_MAIN_CALL *MI_MainFunction)(
    _In_ MI_Server *server);

/* Qualifier and parameter sets */

typedef struct _MI_QualifierSetFT
{
    MI_Result (MI_CALL *GetQualifierCount)(
        _In_ const MI_QualifierSet *self,
        _Out_ MI_Uint32 *count);

    MI_Result (MI_CALL *GetQualifierAt)(
        _In_ const MI_QualifierSet *self,
        MI_Uint32 index,
        _Outptr_result_z_ const MI_Char **name,
        _Out_ MI_Type *qualifierType,
        _Out_ MI_Uint32 *qualifierFlags,
        _Out_ MI_Value *qualifierValue);

    MI_Result (MI_CALL *GetQualifier)(
        _In_ const MI_QualifierSet *self,
        _In_z_ const MI_Char *name,
        _Out_ MI_Type *qualifierType,
        _Out_ MI_Uint32 *qualifierFlags,
        _Out_ MI_Value *qualifierValue,
        _Out_opt_ MI_Uint32 *index);
} MI_QualifierSetFT;

struct _MI_QualifierSet
{
    MI_Uint64 reserved1;
    ptrdiff_t reserved2;
    const MI_QualifierSetFT *ft;
};

typedef struct _MI_ParameterSetFT
{
    MI_Result (MI_CALL *GetMethodReturnType)(
        _In_ const MI_ParameterSet *self,
        _Out_ MI_Type *returnType,
        _Out_ MI_QualifierSet *qualifierSet);

    MI_Result (MI_CALL *GetParameterCount)(
        _In_ const MI_ParameterSet *self,
        _Out_ MI_Uint32 *count);

    MI_Result (MI_CALL *GetParameterAt)(
        _In_ const MI_ParameterSet *self,
        MI_Uint32 index,
        _Outptr_result_z_ const MI_Char **name,
        _Out_ MI_Type *parameterType,
        _Outptr_result_maybenull_z_ MI_Char **referenceClass,
        _Out_ MI_QualifierSet *qualifierSet);

    MI_Result (MI_CALL *GetParameter)(
        _In_ const MI_ParameterSet *self,
        _In_z_ const MI_Char *name,
        _Out_ MI_Type *parameterType,
        _Outptr_result_maybenull_z_ MI_Char **referenceClass,
        _Out_ MI_QualifierSet *qualifierSet,
        _Out_ MI_Uint32 *index);
} MI_ParameterSetFT;

struct _MI_ParameterSet
{
    MI_Uint64 reserved1;
    ptrdiff_t reserved2;
    const MI_ParameterSetFT *ft;
};

/* Classes */

typedef struct _MI_ClassFT
{
    MI_Result (MI_CALL *GetClassName)(
        _In_ const MI_Class *self,
        _Outptr_result_maybenull_z_ const MI_Char **className);

    MI_Result (MI_CALL *GetNameSpace)(
        _In_ const MI_Class *self,
        _Outptr_result_maybenull_z_ const MI_Char **nameSpace);

    MI_Result (MI_CALL *GetServerName)(
        _In_ const MI_Class *self,
        _Outptr_result_maybenull_z_ const MI_Char **serverName);

    MI_Result (MI_CALL *GetElementCount)(
        _In_ const MI_Class *self,
        _Out_ MI_Uint32 *count);

    MI_Result (MI_CALL *GetElement)(
        _In_ const MI_Class *self,
        _In_z_ const MI_Char *name,
        _Out_opt_ MI_Value *value,
        _Out_opt_ MI_Boolean *valueExists,
        _Out_opt_ MI_Type *type,
        _Outptr_opt_result_maybenull_z_ MI_Char **referenceClass,
        _Out_opt_ MI_QualifierSet *qualifierSet,
        _Out_opt_ MI_Uint32 *flags,
        _Out_opt_ MI_Uint32 *index);

    MI_Result (MI_CALL *GetElementAt)(
        _In_ const MI_Class *self,
        MI_Uint32 index,
        _Outptr_result_z_ const MI_Char **name,
        _Out_opt_ MI_Value *value,
        _Out_opt_ MI_Boolean *valueExists,
        _Out_opt_ MI_Type *type,
        _Outptr_opt_result_maybenull_z_ MI_Char **referenceClass,
        _Out_opt_ MI_QualifierSet *qualifierSet,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetClassQualifierSet)(
        _In_ const MI_Class *self,
        _Out_opt_ MI_QualifierSet *qualifierSet);

    MI_Result (MI_CALL *GetMethodCount)(
        _In_ const MI_Class *self,
        _Out_ MI_Uint32 *count);

    MI_Result (MI_CALL *GetMethodAt)(
        _In_ const MI_Class *self,
        MI_Uint32 index,
        _Outptr_result_z_ const MI_Char **name,
        _Out_opt_ MI_QualifierSet *qualifierSet,
        _Out_opt_ MI_ParameterSet *parameterSet);

    MI_Result (MI_CALL *GetMethod)(
        _In_ const MI_Class *self,
        _In_z_ const MI_Char *name,
        _Out_opt_ MI_QualifierSet *qualifierSet,
        _Out_opt_ MI_ParameterSet *parameterSet,
        _Out_opt_ MI_Uint32 *index);

    MI_Result (MI_CALL *GetParentClassName)(
        _In_ const MI_Class *self,
        _Outptr_result_maybenull_z_ const MI_Char **name);

    MI_Result (MI_CALL *GetParentClass)(
        _In_ const MI_Class *self,
        _Outptr_ MI_Class **parentClass);

    MI_Result (MI_CALL *Delete)(
        _Inout_ MI_Class *self);

    MI_Result (MI_CALL *Clone)(
        _In_ const MI_Class *self,
        _Outptr_ MI_Class **newClass);
} MI_ClassFT;

struct _MI_Class
{
    const MI_ClassFT *ft;
    MI_CONST MI_ClassDecl *classDecl;
    MI_CONST MI_Char *namespaceName;
    MI_CONST MI_Char *serverName;
    ptrdiff_t reserved[4];
};

/* Operation callbacks */

typedef void (MI_CALL *MI_OperationCallback_PromptUser)(
    _In_ MI_Operation *operation,
    _In_opt_ void *callbackContext,
    _In_z_ const MI_Char *message,
    MI_PromptType promptType,
    _In_ MI_Result (MI_CALL *promptUserResult)(
        _In_ MI_Operation *operation,
        MI_OperationCallback_ResponseType response));

typedef void (MI_CALL *MI_OperationCallback_WriteError)(
    _In_ MI_Operation *operation,
    _In_opt_ void *callbackContext,
    _In_ MI_Instance *instance,
    _In_ MI_Result (MI_CALL *writeErrorResult)(
        _In_ MI_Operation *operation,
        MI_OperationCallback_ResponseType response));

typedef void (MI_CALL *MI_OperationCallback_WriteMessage)(
    _In_ MI_Operation *operation,
    _In_opt_ void *callbackContext,
    MI_Uint32 channel,
    _In_z_ const MI_Char *message);

typedef void (MI_CALL *MI_OperationCallback_WriteProgress)(
    _In_ MI_Operation *operation,
    _In_opt_ void *callbackContext,
    _In_z_ const MI_Char *activity,
    _In_z_ const MI_Char *currentOperation,
    _In_z_ const MI_Char *statusDescription,
    MI_Uint32 percentageComplete,
    MI_Uint32 secondsRemaining);

typedef void (MI_CALL *MI_OperationCallback_Instance)(
    _In_ MI_Operation *operation,
    _In_opt_ void *callbackContext,
    _In_opt_ const MI_Instance *instance,
    MI_Boolean moreResults,
    MI_Result resultCode,
    _In_opt_z_ const MI_Char *errorString,
    _In_opt_ const MI_Instance *errorDetails,
    _In_opt_ MI_Result (MI_CALL *resultAcknowledgement)(
        _In_ MI_Operation *operation));

typedef void (MI_CALL *MI_OperationCallback_StreamedParameter)(
    _In_ MI_Operation *operation,
    _In_opt_ void *callbackContext,
    _In_z_ const MI_Char *parameterName,
    MI_Type resultType,
    _In_ const MI_Value *result,
    _In_opt_ MI_Result (MI_CALL *resultAcknowledgement)(
        _In_ MI_Operation *operation));

typedef void (MI_CALL *MI_OperationCallback_Indication)(
    _In_ MI_Operation *operation,
    _In_opt_ void *callbackContext,
    _In_opt_ const MI_Instance *instance,
    _In_opt_z_ const MI_Char *bookmark,
    _In_opt_z_ const MI_Char *machineID,
    MI_Boolean moreResults,
    MI_Result resultCode,
    _In_opt_z_ const MI_Char *errorString,
    _In_opt_ const MI_Instance *errorDetails,
    _In_opt_ MI_Result (MI_CALL *resultAcknowledgement)(
        _In_ MI_Operation *operation));

typedef void (MI_CALL *MI_OperationCallback_Class)(
    _In_ MI_Operation *operation,
    _In_opt_ void *callbackContext,
    _In_opt_ const MI_Class *classResult,
    MI_Boolean moreResults,
    MI_Result resultCode,
    _In_opt_z_ const MI_Char *errorString,
    _In_opt_ const MI_Instance *errorDetails,
    _In_opt_ MI_Result (MI_CALL *resultAcknowledgement)(
        _In_ MI_Operation *operation));

typedef struct _MI_OperationCallbacks
{
    void *callbackContext;
    MI_OperationCallback_PromptUser promptUser;
    MI_OperationCallback_WriteError writeError;
    MI_OperationCallback_WriteMessage writeMessage;
    MI_OperationCallback_WriteProgress writeProgress;
    MI_OperationCallback_Instance instanceResult;
    MI_OperationCallback_Indication indicationResult;
    MI_OperationCallback_Class classResult;
    MI_OperationCallback_StreamedParameter streamedParameterResult;
} MI_OperationCallbacks;

#define MI_OPERATIONCALLBACKS_NULL { NULL }

typedef struct _MI_SessionCallbacks
{
    void *callbackContext;

    void (MI_CALL *writeMessage)(
        _In_ MI_Application *application,
        _In_opt_ void *callbackContext,
        MI_Uint32 channel,
        _In_z_ const MI_Char *message);

    void (MI_CALL *writeError)(
        _In_ MI_Application *application,
        _In_opt_ void *callbackContext,
        _In_ MI_Instance *instance);
} MI_SessionCallbacks;

#define MI_SESSIONCALLBACKS_NULL { NULL }

/* Credentials */

typedef struct _MI_UsernamePasswordCreds
{
    const MI_Char *domain;
    const MI_Char *username;
    const MI_Char *password;
} MI_UsernamePasswordCreds;

typedef struct _MI_UserCredentials
{
    const MI_Char *authenticationType;
    union
    {
        MI_UsernamePasswordCreds usernamePassword;
        const MI_Char *certificateThumbprint;
    } credentials;
} MI_UserCredentials;

/* Subscription delivery options */

typedef struct _MI_SubscriptionDeliveryOptionsFT
{
    MI_Result (MI_CALL *SetString)(
        _Inout_ MI_SubscriptionDeliveryOptions *options,
        _In_z_ const MI_Char *optionName,
        _In_z_ const MI_Char *value,
        MI_Uint32 flags);

    MI_Result (MI_CALL *SetNumber)(
        _Inout_ MI_SubscriptionDeliveryOptions *options,
        _In_z_ const MI_Char *optionName,
        MI_Uint32 value,
        MI_Uint32 flags);

    MI_Result (MI_CALL *SetDateTime)(
        _Inout_ MI_SubscriptionDeliveryOptions *options,
        _In_z_ const MI_Char *optionName,
        _In_ const MI_Datetime *value,
        MI_Uint32 flags);

    MI_Result (MI_CALL *SetInterval)(
        _Inout_ MI_SubscriptionDeliveryOptions *options,
        _In_z_ const MI_Char *optionName,
        _In_ const MI_Interval *value,
        MI_Uint32 flags);

    MI_Result (MI_CALL *AddCredentials)(
        _Inout_ MI_SubscriptionDeliveryOptions *options,
        _In_z_ const MI_Char *optionName,
        _In_ const MI_UserCredentials *credentials,
        MI_Uint32 flags);

    MI_Result (MI_CALL *Delete)(
        _Inout_ MI_SubscriptionDeliveryOptions *self);

    MI_Result (MI_CALL *GetString)(
        _In_ MI_SubscriptionDeliveryOptions *options,
        _In_z_ const MI_Char *optionName,
        _Outptr_result_z_ const MI_Char **value,
        _Out_opt_ MI_Uint32 *index,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetNumber)(
        _In_ MI_SubscriptionDeliveryOptions *options,
        _In_z_ const MI_Char *optionName,
        _Out_ MI_Uint32 *value,
        _Out_opt_ MI_Uint32 *index,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetDateTime)(
        _In_ MI_SubscriptionDeliveryOptions *options,
        _In_z_ const MI_Char *optionName,
        _Out_ MI_Datetime *value,
        _Out_opt_ MI_Uint32 *index,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetInterval)(
        _In_ MI_SubscriptionDeliveryOptions *options,
        _In_z_ const MI_Char *optionName,
        _Out_ MI_Interval *value,
        _Out_opt_ MI_Uint32 *index,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetOptionCount)(
        _In_ MI_SubscriptionDeliveryOptions *options,
        _Out_opt_ MI_Uint32 *count);

    MI_Result (MI_CALL *GetOptionAt)(
        _In_ MI_SubscriptionDeliveryOptions *options,
        MI_Uint32 index,
        _Outptr_result_z_ const MI_Char **optionName,
        _Out_ MI_Value *value,
        _Out_ MI_Type *type,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetOption)(
        _In_ MI_SubscriptionDeliveryOptions *options,
        _In_z_ const MI_Char *optionName,
        _Out_ MI_Value *value,
        _Out_ MI_Type *type,
        _Out_opt_ MI_Uint32 *index,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetCredentialsCount)(
        _In_ MI_SubscriptionDeliveryOptions *options,
        _Out_ MI_Uint32 *count);

    MI_Result (MI_CALL *GetCredentialsAt)(
        _In_ MI_SubscriptionDeliveryOptions *options,
        MI_Uint32 index,
        _Outptr_result_z_ const MI_Char **optionName,
        _Out_ MI_UserCredentials *credentials,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetCredentialsPasswordAt)(
        _In_ MI_SubscriptionDeliveryOptions *options,
        MI_Uint32 index,
        _Outptr_result_z_ const MI_Char **optionName,
        _Out_writes_to_opt_(bufferLength, *passwordLength) MI_Char *password,
        MI_Uint32 bufferLength,
        _Out_ MI_Uint32 *passwordLength,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *Clone)(
        _In_ const MI_SubscriptionDeliveryOptions *self,
        _Out_ MI_SubscriptionDeliveryOptions *newSubscriptionDeliveryOptions);
} MI_SubscriptionDeliveryOptionsFT;

struct _MI_SubscriptionDeliveryOptions
{
    MI_Uint64 reserved1;
    ptrdiff_t reserved2;
    const MI_SubscriptionDeliveryOptionsFT *ft;
};

#define MI_SUBSCRIPTIONDELIVERYOPTIONS_NULL { 0, 0, NULL }

/* Serialization */

struct _MI_Serializer
{
    MI_Uint64 reserved1;
    ptrdiff_t reserved2;
};

struct _MI_Deserializer
{
    MI_Uint64 reserved1;
    ptrdiff_t reserved2;
};

typedef struct _MI_SerializerFT
{
    MI_Result (MI_CALL *Close)(
        _Inout_ MI_Serializer *serializer);

    MI_Result (MI_CALL *SerializeClass)(
        _Inout_ MI_Serializer *serializer,
        MI_Uint32 flags,
        _In_ const MI_Class *classObject,
        _Out_writes_bytes_opt_(clientBufferLength) MI_Uint8 *clientBuffer,
        MI_Uint32 clientBufferLength,
        _Out_ MI_Uint32 *clientBufferNeeded);

    MI_Result (MI_CALL *SerializeInstance)(
        _Inout_ MI_Serializer *serializer,
        MI_Uint32 flags,
        _In_ const MI_Instance *instanceObject,
        _Out_writes_bytes_opt_(clientBufferLength) MI_Uint8 *clientBuffer,
        MI_Uint32 clientBufferLength,
        _Out_ MI_Uint32 *clientBufferNeeded);
} MI_SerializerFT;

typedef MI_Result (MI_CALL *MI_Deserializer_ClassObjectNeeded)(
    _In_opt_ void *context,
    _In_opt_z_ const MI_Char *serverName,
    _In_opt_z_ const MI_Char *namespaceName,
    _In_z_ const MI_Char *className,
    _Outptr_ MI_Class **requestedClassObject);

typedef struct _MI_DeserializerFT
{
    MI_Result (MI_CALL *Close)(
        _Inout_ MI_Deserializer *deserializer);

    MI_Result (MI_CALL *DeserializeClass)(
        _Inout_ MI_Deserializer *deserializer,
        MI_Uint32 flags,
        _In_reads_(serializedBufferLength) MI_Uint8 *serializedBuffer,
        MI_Uint32 serializedBufferLength,
        _In_opt_ MI_Class *parentClass,
        _In_opt_z_ const MI_Char *serverName,
        _In_opt_z_ const MI_Char *namespaceName,
        _In_opt_ MI_Deserializer_ClassObjectNeeded classObjectNeeded,
        _In_opt_ void *classObjectNeededContext,
        _Out_opt_ MI_Uint32 *serializedBufferRead,
        _Outptr_ MI_Class **classObject,
        _Outptr_opt_result_maybenull_ MI_Instance **cimErrorDetails);

    MI_Result (MI_CALL *Class_GetClassName)(
        _Inout_ MI_Deserializer *deserializer,
        _In_reads_(serializedBufferLength) MI_Uint8 *serializedBuffer,
        MI_Uint32 serializedBufferLength,
        _Out_writes_opt_(*classNameLength) MI_Char *className,
        _Inout_ MI_Uint32 *classNameLength,
        _Outptr_opt_result_maybenull_ MI_Instance **cimErrorDetails);

    MI_Result (MI_CALL *Class_GetParentClassName)(
        _Inout_ MI_Deserializer *deserializer,
        _In_reads_(serializedBufferLength) MI_Uint8 *serializedBuffer,
        MI_Uint32 serializedBufferLength,
        _Out_writes_opt_(*parentClassNameLength) MI_Char *parentClassName,
        _Inout_ MI_Uint32 *parentClassNameLength,
        _Outptr_opt_result_maybenull_ MI_Instance **cimErrorDetails);

    MI_Result (MI_CALL *DeserializeInstance)(
        _Inout_ MI_Deserializer *deserializer,
        MI_Uint32 flags,
        _In_reads_(serializedBufferLength) MI_Uint8 *serializedBuffer,
        MI_Uint32 serializedBufferLength,
        _In_reads_opt_(numberClassObjects) MI_Class **classObjects,
        MI_Uint32 numberClassObjects,
        _In_opt_ MI_Deserializer_ClassObjectNeeded classObjectNeeded,
        _In_opt_ void *classObjectNeededContext,
        _Out_opt_ MI_Uint32 *serializedBufferRead,
        _Outptr_ MI_Instance **instanceObject,
        _Outptr_opt_result_maybenull_ MI_Instance **cimErrorDetails);

    MI_Result (MI_CALL *Instance_GetClassName)(
        _Inout_ MI_Deserializer *deserializer,
        _In_reads_(serializedBufferLength) MI_Uint8 *serializedBuffer,
        MI_Uint32 serializedBufferLength,
        _Out_writes_opt_(*classNameLength) MI_Char *className,
        _Inout_ MI_Uint32 *classNameLength,
        _Outptr_opt_result_maybenull_ MI_Instance **cimErrorDetails);
} MI_DeserializerFT;

/* Application */

typedef struct _MI_ApplicationFT
{
    MI_Result (MI_CALL *Close)(
        _Inout_ MI_Application *application);

    MI_Result (MI_CALL *NewSession)(
        _In_ MI_Application *application,
        _In_opt_z_ const MI_Char *protocol,
        _In_opt_z_ const MI_Char *destination,
        _In_opt_ MI_DestinationOptions *options,
        _In_opt_ MI_SessionCallbacks *callbacks,
        _Outptr_opt_result_maybenull_ MI_Instance **extendedError,
        _Out_ MI_Session *session);

    MI_Result (MI_CALL *NewHostedProvider)(
        _In_ MI_Application *application,
        _In_z_ const MI_Char *namespaceName,
        _In_z_ const MI_Char *providerName,
        _In_ MI_MainFunction mi_Main,
        _Outptr_opt_result_maybenull_ MI_Instance **extendedError,
        _Out_ MI_HostedProvider *provider);

    MI_Result (MI_CALL *NewInstance)(
        _In_ MI_Application *application,
        _In_z_ const MI_Char *className,
        _In_opt_ const MI_ClassDecl *classRTTI,
        _Outptr_ MI_Instance **instance);

    MI_Result (MI_CALL *NewDestinationOptions)(
        _In_ MI_Application *application,
        _Out_ MI_DestinationOptions *options);

    MI_Result (MI_CALL *NewOperationOptions)(
        _In_ MI_Application *application,
        MI_Boolean customOptionsMustUnderstand,
        _Out_ MI_OperationOptions *options);

    MI_Result (MI_CALL *NewSubscriptionDeliveryOptions)(
        _In_ MI_Application *application,
        MI_SubscriptionDeliveryType deliveryType,
        _Out_ MI_SubscriptionDeliveryOptions *deliveryOptions);

    MI_Result (MI_CALL *NewSerializer)(
        _In_ MI_Application *application,
        MI_Uint32 flags,
        _In_z_ MI_Char *format,
        _Out_ MI_Serializer *serializer);

    MI_Result (MI_CALL *NewDeserializer)(
        _In_ MI_Application *application,
        MI_Uint32 flags,
        _In_z_ MI_Char *format,
        _Out_ MI_Deserializer *deserializer);

    MI_Result (MI_CALL *NewInstanceFromClass)(
        _In_ MI_Application *application,
        _In_z_ const MI_Char *className,
        _In_opt_ const MI_Class *classObject,
        _Outptr_ MI_Instance **instance);

    MI_Result (MI_CALL *NewClass)(
        _In_ MI_Application *application,
        _In_ const MI_ClassDecl *classDecl,
        _In_opt_z_ const MI_Char *namespaceName,
        _In_opt_z_ const MI_Char *serverName,
        _Outptr_ MI_Class **classObject);
} MI_ApplicationFT;

typedef struct _MI_HostedProviderFT
{
    MI_Result (MI_CALL *Close)(
        _Inout_ MI_HostedProvider *hostedProvider);

    MI_Result (MI_CALL *GetApplication)(
        _In_ MI_HostedProvider *hostedProvider,
        _Out_ MI_Application *application);
} MI_HostedProviderFT;

/* Session */

typedef struct _MI_SessionFT
{
    MI_Result (MI_CALL *Close)(
        _Inout_ MI_Session *session,
        _In_opt_ void *completionContext,
        _In_opt_ void (MI_CALL *completionCallback)(
            _In_opt_ void *completionContext));

    MI_Result (MI_CALL *GetApplication)(
        _In_ MI_Session *session,
        _Out_ MI_Application *application);

    void (MI_CALL *GetInstance)(
        _In_ MI_Session *session,
        MI_Uint32 flags,
        _In_opt_ MI_OperationOptions *options,
        _In_opt_z_ const MI_Char *namespaceName,
        _In_ const MI_Instance *inboundInstance,
        _In_opt_ MI_OperationCallbacks *callbacks,
        _Out_ MI_Operation *operation);

    void (MI_CALL *ModifyInstance)(
        _In_ MI_Session *session,
        MI_Uint32 flags,
        _In_opt_ MI_OperationOptions *options,
        _In_opt_z_ const MI_Char *namespaceName,
        _In_ const MI_Instance *inboundInstance,
        _In_opt_ MI_OperationCallbacks *callbacks,
        _Out_ MI_Operation *operation);

    void (MI_CALL *CreateInstance)(
        _In_ MI_Session *session,
        MI_Uint32 flags,
        _In_opt_ MI_OperationOptions *options,
        _In_opt_z_ const MI_Char *namespaceName,
        _In_ const MI_Instance *inboundInstance,
        _In_opt_ MI_OperationCallbacks *callbacks,
        _Out_ MI_Operation *operation);

    void (MI_CALL *DeleteInstance)(
        _In_ MI_Session *session,
        MI_Uint32 flags,
        _In_opt_ MI_OperationOptions *options,
        _In_opt_z_ const MI_Char *namespaceName,
        _In_ const MI_Instance *inboundInstance,
        _In_opt_ MI_OperationCallbacks *callbacks,
        _Out_ MI_Operation *operation);

    void (MI_CALL *Invoke)(
        _In_ MI_Session *session,
        MI_Uint32 flags,
        _In_opt_ MI_OperationOptions *options,
        _In_opt_z_ const MI_Char *namespaceName,
        _In_opt_z_ const MI_Char *className,
        _In_z_ const MI_Char *methodName,
        _In_opt_ const MI_Instance *inboundInstance,
        _In_opt_ const MI_Instance *inboundProperties,
        _In_opt_ MI_OperationCallbacks *callbacks,
        _Out_ MI_Operation *operation);

    void (MI_CALL *EnumerateInstances)(
        _In_ MI_Session *session,
        MI_Uint32 flags,
        _In_opt_ MI_OperationOptions *options,
        _In_opt_z_ const MI_Char *namespaceName,
        _In_z_ const MI_Char *className,
        MI_Boolean keysOnly,
        _In_opt_ MI_OperationCallbacks *callbacks,
        _Out_ MI_Operation *operation);

    void (MI_CALL *QueryInstances)(
        _In_ MI_Session *session,
        MI_Uint32 flags,
        _In_opt_ MI_OperationOptions *options,
        _In_opt_z_ const MI_Char *namespaceName,
        _In_opt_z_ const MI_Char *queryDialect,
        _In_z_ const MI_Char *queryExpression,
        _In_opt_ MI_OperationCallbacks *callbacks,
        _Out_ MI_Operation *operation);

    void (MI_CALL *AssociatorInstances)(
        _In_ MI_Session *session,
        MI_Uint32 flags,
        _In_opt_ MI_OperationOptions *options,
        _In_opt_z_ const MI_Char *namespaceName,
        _In_ const MI_Instance *instanceKeys,
        _In_opt_z_ const MI_Char *assocClass,
        _In_opt_z_ const MI_Char *resultClass,
        _In_opt_z_ const MI_Char *role,
        _In_opt_z_ const MI_Char *resultRole,
        MI_Boolean keysOnly,
        _In_opt_ MI_OperationCallbacks *callbacks,
        _Out_ MI_Operation *operation);

    void (MI_CALL *ReferenceInstances)(
        _In_ MI_Session *session,
        MI_Uint32 flags,
        _In_opt_ MI_OperationOptions *options,
        _In_opt_z_ const MI_Char *namespaceName,
        _In_ const MI_Instance *instanceKeys,
        _In_opt_z_ const MI_Char *resultClass,
        _In_opt_z_ const MI_Char *role,
        MI_Boolean keysOnly,
        _In_opt_ MI_OperationCallbacks *callbacks,
        _Out_ MI_Operation *operation);

    void (MI_CALL *Subscribe)(
        _In_ MI_Session *session,
        MI_Uint32 flags,
        _In_opt_ MI_OperationOptions *options,
        _In_opt_z_ const MI_Char *namespaceName,
        _In_opt_z_ const MI_Char *queryDialect,
        _In_z_ const MI_Char *queryExpression,
        _In_opt_ const MI_SubscriptionDeliveryOptions *deliverOptions,
        _In_opt_ MI_OperationCallbacks *callbacks,
        _Out_ MI_Operation *operation);

    void (MI_CALL *GetClass)(
        _In_ MI_Session *session,
        MI_Uint32 flags,
        _In_opt_ MI_OperationOptions *options,
        _In_opt_z_ const MI_Char *namespaceName,
        _In_z_ const MI_Char *className,
        _In_opt_ MI_OperationCallbacks *callbacks,
        _Out_ MI_Operation *operation);

    void (MI_CALL *EnumerateClasses)(
        _In_ MI_Session *session,
        MI_Uint32 flags,
        _In_opt_ MI_OperationOptions *options,
        _In_opt_z_ const MI_Char *namespaceName,
        _In_opt_z_ const MI_Char *className,
        MI_Boolean classNamesOnly,
        _In_opt_ MI_OperationCallbacks *callbacks,
        _Out_ MI_Operation *operation);

    void (MI_CALL *TestConnection)(
        _In_ MI_Session *session,
        MI_Uint32 flags,
        _In_opt_ MI_OperationCallbacks *callbacks,
        _Out_ MI_Operation *operation);
} MI_SessionFT;

/* Operation */

typedef struct _MI_OperationFT
{
    MI_Result (MI_CALL *Close)(
        _Inout_ MI_Operation *operation);

    MI_Result (MI_CALL *Cancel)(
        _Inout_ MI_Operation *operation,
        MI_CancellationReason reason);

    MI_Result (MI_CALL *GetSession)(
        _In_ MI_Operation *operation,
        _Out_ MI_Session *session);

    MI_Result (MI_CALL *GetInstance)(
        _In_ MI_Operation *operation,
        _Outptr_result_maybenull_ const MI_Instance **instance,
        _Out_opt_ MI_Boolean *moreResults,
        _Out_opt_ MI_Result *result,
        _Outptr_opt_result_maybenull_z_ const MI_Char **errorMessage,
        _Outptr_opt_result_maybenull_ const MI_Instance **completionDetails);

    MI_Result (MI_CALL *GetIndication)(
        _In_ MI_Operation *operation,
        _Outptr_result_maybenull_ const MI_Instance **instance,
        _Outptr_opt_result_maybenull_z_ const MI_Char **bookmark,
        _Outptr_opt_result_maybenull_z_ const MI_Char **machineID,
        _Out_opt_ MI_Boolean *moreResults,
        _Out_opt_ MI_Result *result,
        _Outptr_opt_result_maybenull_z_ const MI_Char **errorMessage,
        _Outptr_opt_result_maybenull_ const MI_Instance **completionDetails);

    MI_Result (MI_CALL *GetClass)(
        _In_ MI_Operation *operation,
        _Outptr_result_maybenull_ const MI_Class **classResult,
        _Out_opt_ MI_Boolean *moreResults,
        _Out_opt_ MI_Result *result,
        _Outptr_opt_result_maybenull_z_ const MI_Char **errorMessage,
        _Outptr_opt_result_maybenull_ const MI_Instance **completionDetails);
} MI_OperationFT;

/* Destination and operation options */

typedef struct _MI_DestinationOptionsFT
{
    void (MI_CALL *Delete)(
        _Inout_ MI_DestinationOptions *options);

    MI_Result (MI_CALL *SetString)(
        _Inout_ MI_DestinationOptions *options,
        _In_z_ const MI_Char *optionName,
        _In_z_ const MI_Char *value,
        MI_Uint32 flags);

    MI_Result (MI_CALL *SetNumber)(
        _Inout_ MI_DestinationOptions *options,
        _In_z_ const MI_Char *optionName,
        MI_Uint32 value,
        MI_Uint32 flags);

    MI_Result (MI_CALL *AddCredentials)(
        _Inout_ MI_DestinationOptions *options,
        _In_z_ const MI_Char *optionName,
        _In_ const MI_UserCredentials *credentials,
        MI_Uint32 flags);

    MI_Result (MI_CALL *GetString)(
        _In_ MI_DestinationOptions *options,
        _In_z_ const MI_Char *optionName,
        _Outptr_result_z_ const MI_Char **value,
        _Out_opt_ MI_Uint32 *index,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetNumber)(
        _In_ MI_DestinationOptions *options,
        _In_z_ const MI_Char *optionName,
        _Out_ MI_Uint32 *value,
        _Out_opt_ MI_Uint32 *index,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetOptionCount)(
        _In_ MI_DestinationOptions *options,
        _Out_ MI_Uint32 *count);

    MI_Result (MI_CALL *GetOptionAt)(
        _In_ MI_DestinationOptions *options,
        MI_Uint32 index,
        _Outptr_result_z_ const MI_Char **optionName,
        _Out_ MI_Value *value,
        _Out_ MI_Type *type,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetOption)(
        _In_ MI_DestinationOptions *options,
        _In_z_ const MI_Char *optionName,
        _Out_ MI_Value *value,
        _Out_ MI_Type *type,
        _Out_opt_ MI_Uint32 *index,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetCredentialsCount)(
        _In_ MI_DestinationOptions *options,
        _Out_ MI_Uint32 *count);

    MI_Result (MI_CALL *GetCredentialsAt)(
        _In_ MI_DestinationOptions *options,
        MI_Uint32 index,
        _Outptr_result_z_ const MI_Char **optionName,
        _Out_ MI_UserCredentials *credentials,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetCredentialsPasswordAt)(
        _In_ MI_DestinationOptions *options,
        MI_Uint32 index,
        _Outptr_result_z_ const MI_Char **optionName,
        _Out_writes_to_opt_(bufferLength, *passwordLength) MI_Char *password,
        MI_Uint32 bufferLength,
        _Out_ MI_Uint32 *passwordLength,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *Clone)(
        _In_ const MI_DestinationOptions *self,
        _Out_ MI_DestinationOptions *newDestinationOptions);

    MI_Result (MI_CALL *SetInterval)(
        _Inout_ MI_DestinationOptions *options,
        _In_z_ const MI_Char *optionName,
        _In_ const MI_Interval *value,
        MI_Uint32 flags);

    MI_Result (MI_CALL *GetInterval)(
        _In_ MI_DestinationOptions *options,
        _In_z_ const MI_Char *optionName,
        _Out_ MI_Interval *value,
        _Out_opt_ MI_Uint32 *index,
        _Out_opt_ MI_Uint32 *flags);
} MI_DestinationOptionsFT;

typedef struct _MI_OperationOptionsFT
{
    void (MI_CALL *Delete)(
        _Inout_ MI_OperationOptions *options);

    MI_Result (MI_CALL *SetString)(
        _Inout_ MI_OperationOptions *options,
        _In_z_ const MI_Char *optionName,
        _In_z_ const MI_Char *value,
        MI_Uint32 flags);

    MI_Result (MI_CALL *SetNumber)(
        _Inout_ MI_OperationOptions *options,
        _In_z_ const MI_Char *optionName,
        MI_Uint32 value,
        MI_Uint32 flags);

    MI_Result (MI_CALL *SetCustomOption)(
        _Inout_ MI_OperationOptions *options,
        _In_z_ const MI_Char *optionName,
        MI_Type valueType,
        _In_ const MI_Value *value,
        MI_Boolean mustComply,
        MI_Uint32 flags);

    MI_Result (MI_CALL *GetString)(
        _In_ MI_OperationOptions *options,
        _In_z_ const MI_Char *optionName,
        _Outptr_result_z_ const MI_Char **value,
        _Out_opt_ MI_Uint32 *index,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetNumber)(
        _In_ MI_OperationOptions *options,
        _In_z_ const MI_Char *optionName,
        _Out_ MI_Uint32 *value,
        _Out_opt_ MI_Uint32 *index,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetOptionCount)(
        _In_ MI_OperationOptions *options,
        _Out_ MI_Uint32 *count);

    MI_Result (MI_CALL *GetOptionAt)(
        _In_ MI_OperationOptions *options,
        MI_Uint32 index,
        _Outptr_result_z_ const MI_Char **optionName,
        _Out_ MI_Value *value,
        _Out_ MI_Type *type,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetOption)(
        _In_ MI_OperationOptions *options,
        _In_z_ const MI_Char *optionName,
        _Out_ MI_Value *value,
        _Out_ MI_Type *type,
        _Out_opt_ MI_Uint32 *index,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *GetEnabledChannels)(
        _In_ MI_OperationOptions *options,
        _In_z_ const MI_Char *optionName,
        _Out_writes_to_opt_(bufferLength, *channelCount) MI_Uint32 *channels,
        MI_Uint32 bufferLength,
        _Out_ MI_Uint32 *channelCount,
        _Out_opt_ MI_Uint32 *flags);

    MI_Result (MI_CALL *Clone)(
        _In_ const MI_OperationOptions *self,
        _Out_ MI_OperationOptions *newOperationOptions);

    MI_Result (MI_CALL *SetInterval)(
        _Inout_ MI_OperationOptions *options,
        _In_z_ const MI_Char *optionName,
        _In_ const MI_Interval *value,
        MI_Uint32 flags);

    MI_Result (MI_CALL *GetInterval)(
        _In_ MI_OperationOptions *options,
        _In_z_ const MI_Char *optionName,
        _Out_ MI_Interval *value,
        _Out_opt_ MI_Uint32 *index,
        _Out_opt_ MI_Uint32 *flags);
} MI_OperationOptionsFT;

/* Handles */

struct _MI_Application
{
    MI_Uint64 reserved1;
    ptrdiff_t reserved2;
    const MI_ApplicationFT *ft;
};

struct _MI_Session
{
    MI_Uint64 reserved1;
    ptrdiff_t reserved2;
    const MI_SessionFT *ft;
};

struct _MI_Operation
{
    MI_Uint64 reserved1;
    ptrdiff_t reserved2;
    const MI_OperationFT *ft;
};

struct _MI_HostedProvider
{
    MI_Uint64 reserved1;
    ptrdiff_t reserved2;
    const MI_HostedProviderFT *ft;
};

struct _MI_DestinationOptions
{
    MI_Uint64 reserved1;
    ptrdiff_t reserved2;
    const MI_DestinationOptionsFT *ft;
};

struct _MI_OperationOptions
{
    MI_Uint64 reserved1;
    ptrdiff_t reserved2;
    const MI_OperationOptionsFT *ft;
};

#define MI_APPLICATION_NULL        { 0, 0, NULL }
#define MI_SESSION_NULL            { 0, 0, NULL }
#define MI_OPERATION_NULL          { 0, 0, NULL }
#define MI_HOSTEDPROVIDER_NULL     { 0, 0, NULL }
#define MI_DESTINATIONOPTIONS_NULL { 0, 0, NULL }
#define MI_OPERATIONOPTIONS_NULL   { 0, 0, NULL }

/* Utilities */

typedef struct _MI_UtilitiesFT
{
    MI_ErrorCategory (MI_CALL *MapErrorToMiErrorCategory)(
        _In_z_ MI_Char *errorType,
        MI_Uint32 error);

    MI_Result (MI_CALL *CimErrorFromErrorCode)(
        MI_Uint32 error,
        _In_z_ const MI_Char *errorType,
        _In_z_ const MI_Char *errorMessage,
        _Outptr_ MI_Instance **cimError);
} MI_UtilitiesFT;

/* Client function table */

typedef struct _MI_ClientFT_V1
{
    const MI_ApplicationFT *applicationFT;
    const MI_SessionFT *sessionFT;
    const MI_OperationFT *operationFT;
    const MI_HostedProviderFT *hostedProviderFT;
    const MI_SerializerFT *serializerFT;
    const MI_DeserializerFT *deserializerFT;
    const MI_SubscriptionDeliveryOptionsFT *subscribeDeliveryOptionsFT;
    const MI_DestinationOptionsFT *destinationOptionsFT;
    const MI_OperationOptionsFT *operationOptionsFT;
    const MI_UtilitiesFT *utilitiesFT;
} MI_ClientFT_V1;

#ifndef MI_CALL_VERSION
#define MI_CALL_VERSION 1
#endif

#ifndef _MI_BUILDING_MI_DLL
__declspec(dllimport) const MI_ClientFT_V1 *mi_clientFT_V1;
#endif

#define mi_clientFT mi_clientFT_V1

MI_Result
MI_MAIN_CALL
MI_Application_InitializeV1(
    MI_Uint32 flags,
    _In_opt_z_ const MI_Char *applicationID,
    _Outptr_opt_result_maybenull_ MI_Instance **extendedError,
    _Out_ MI_Application *application);

#define MI_Application_Initialize MI_Application_InitializeV1

#ifdef __cplusplus
}
#endif

#pragma pack(pop)

#endif /* _MI_h */
