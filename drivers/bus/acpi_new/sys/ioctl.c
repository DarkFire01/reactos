/*
 * PROJECT:     uACPI-NT
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ACPI IOCTLs on PDOs and filter DOs
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <uacpint.h>
#include <acpiioct.h>
#include <drivers/acpi/acpipath.h>
#include <drivers/acpi/usb4osc.h>
#include <uacpi/tables.h>
#include <uacpi/acpi.h>
#define NDEBUG
#include <debug.h>

/* Codes and signatures the WDK hides below their NTDDI floor */
#ifndef IOCTL_ACPI_GET_DEVICE_INFORMATION
#define IOCTL_ACPI_GET_DEVICE_INFORMATION \
    CTL_CODE(FILE_DEVICE_ACPI, 10, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#endif

#ifndef IOCTL_ACPI_GET_DEVICE_SPECIFIC_DATA
#define IOCTL_ACPI_GET_DEVICE_SPECIFIC_DATA \
    CTL_CODE(FILE_DEVICE_ACPI, 14, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#endif

#ifndef IOCTL_ACPI_EVAL_METHOD_V2
#define IOCTL_ACPI_EVAL_METHOD_V2 \
    CTL_CODE(FILE_DEVICE_ACPI, 15, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#endif

#ifndef IOCTL_ACPI_ASYNC_EVAL_METHOD_V2
#define IOCTL_ACPI_ASYNC_EVAL_METHOD_V2 \
    CTL_CODE(FILE_DEVICE_ACPI, 16, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#endif

#ifndef IOCTL_ACPI_EVAL_METHOD_V2_EX
#define IOCTL_ACPI_EVAL_METHOD_V2_EX \
    CTL_CODE(FILE_DEVICE_ACPI, 17, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#endif

#ifndef IOCTL_ACPI_ASYNC_EVAL_METHOD_V2_EX
#define IOCTL_ACPI_ASYNC_EVAL_METHOD_V2_EX \
    CTL_CODE(FILE_DEVICE_ACPI, 18, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#endif

#ifndef IOCTL_ACPI_GET_DEVICE_INFORMATION_SIGNATURE
#define IOCTL_ACPI_GET_DEVICE_INFORMATION_SIGNATURE 'JieA'
#endif

#ifndef IOCTL_ACPI_GET_DEVICE_SPECIFIC_DATA_SIGNATURE
#define IOCTL_ACPI_GET_DEVICE_SPECIFIC_DATA_SIGNATURE 'HieA'
#endif

/* FILE_DEVICE_ACPI functions without a public contract */
#define UACPINT_ACPI_CTL_CODE(Function) \
    CTL_CODE(FILE_DEVICE_ACPI, Function, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)

#define UACPINT_IOCTL_REGISTER_OPREGION         UACPINT_ACPI_CTL_CODE(2)
#define UACPINT_IOCTL_UNREGISTER_OPREGION       UACPINT_ACPI_CTL_CODE(3)
#define UACPINT_IOCTL_QUERY_BIOS_NAME           UACPINT_ACPI_CTL_CODE(9)
#define UACPINT_IOCTL_TRANSLATE_BIOS_RESOURCES  UACPINT_ACPI_CTL_CODE(11)
#define UACPINT_IOCTL_REGISTER_FIRMWARE_LOCK    UACPINT_ACPI_CTL_CODE(12)
#define UACPINT_IOCTL_UNREGISTER_FIRMWARE_LOCK  UACPINT_ACPI_CTL_CODE(13)

/* Processor object information, same code and layout from Vista to Windows 10 */
#define UACPINT_IOCTL_GET_PROCESSOR_OBJ_INFO    0x00294180u

/* Package nesting limit in both directions */
#define UACPINT_EVAL_MAX_DEPTH                  8

/* Room for an absolute _EX method path */
#define UACPINT_EVAL_PATH_LENGTH                260

/* A namespace name is four characters and the NUL */
#define UACPINT_NODE_NAME_LENGTH                5

/* V2 requests carry arguments with a ULONG DataLength */
#define UACPINT_EVAL_INPUT_SIGNATURE_V2                 'KieA'
#define UACPINT_EVAL_INPUT_SIMPLE_INTEGER_SIGNATURE_V2  'LieA'
#define UACPINT_EVAL_INPUT_SIMPLE_STRING_SIGNATURE_V2   'MieA'
#define UACPINT_EVAL_INPUT_COMPLEX_SIGNATURE_V2         'NieA'
#define UACPINT_EVAL_INPUT_SIGNATURE_V2_EX              'OieA'
#define UACPINT_EVAL_INPUT_SIMPLE_INTEGER_SIGNATURE_V2_EX 'PieA'
#define UACPINT_EVAL_INPUT_SIMPLE_STRING_SIGNATURE_V2_EX  'QieA'
#define UACPINT_EVAL_INPUT_COMPLEX_SIGNATURE_V2_EX      'RieA'
#define UACPINT_EVAL_OUTPUT_SIGNATURE_V2                'KoeA'

/* Argument headers, Type and DataLength */
#define UACPINT_ARG_HEADER_V1                   4
#define UACPINT_ARG_HEADER_V2                   8

/* Signature, Length and Count ahead of the output arguments */
#define UACPINT_EVAL_OUTPUT_HEADER              12

/*
 * Wire format of one eval request
 */
typedef struct _UACPINT_EVAL_FORMAT
{
    BOOLEAN WideHeader;    ///< V2 argument headers
    BOOLEAN WideInteger;   ///< _EX requests, 64 bit integers
} UACPINT_EVAL_FORMAT, *PUACPINT_EVAL_FORMAT;
typedef const UACPINT_EVAL_FORMAT *PCUACPINT_EVAL_FORMAT;

/*
 * Pended evaluation, used when an eval IOCTL arrives above PASSIVE_LEVEL
 */
typedef struct _UACPINT_EVAL_WORK
{
    PIO_WORKITEM          WorkItem;
    uacpi_namespace_node *Node;
    CHAR                  Name[8];
    PIRP                  Irp;
} UACPINT_EVAL_WORK, *PUACPINT_EVAL_WORK;

/*
 * Processor object information reply
 */
typedef struct _UACPINT_PROCESSOR_OBJ_INFO
{
    ULONG ProcessorId;
    ULONG BlockAddress;
    UCHAR BlockLength;
    ULONG ApicId;          ///< only when the caller has room for it
} UACPINT_PROCESSOR_OBJ_INFO, *PUACPINT_PROCESSOR_OBJ_INFO;

C_ASSERT(FIELD_OFFSET(UACPINT_PROCESSOR_OBJ_INFO, ApicId) == 12);
C_ASSERT(sizeof(UACPINT_PROCESSOR_OBJ_INFO) == 16);

static
NTSTATUS
NTAPI
UacpiNtArgumentsToObjects(
    _In_reads_bytes_(BytesAvailable) const UCHAR *First,
    _In_ ULONG Count,
    _In_ ULONG BytesAvailable,
    _In_ PCUACPINT_EVAL_FORMAT Format,
    _In_ ULONG Depth,
    _Out_ uacpi_object_array *Array);

static
VOID
NTAPI
UacpiNtCopyNodeName(
    _In_ uacpi_namespace_node *Node,
    _Out_writes_(UACPINT_NODE_NAME_LENGTH) PCHAR Name)
{
    uacpi_object_name ObjectName = uacpi_namespace_node_name(Node);

    RtlCopyMemory(Name, ObjectName.text, sizeof(ObjectName.text));
    Name[4] = ANSI_NULL;
}

static
NTSTATUS
NTAPI
UacpiNtAllocateObjectArray(
    _Out_ uacpi_object_array *Array,
    _In_ ULONG Count)
{
    Array->count = 0;
    Array->objects = ExAllocatePoolWithTag(NonPagedPool,
                                           Count * sizeof(*Array->objects),
                                           UACPINT_POOL_TAG);
    if (!Array->objects)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Array->objects, Count * sizeof(*Array->objects));
    Array->count = Count;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
UacpiNtFreeObjectArray(
    _Inout_ uacpi_object_array *Array)
{
    uacpi_size i;

    if (!Array->objects)
        return;

    for (i = 0; i < Array->count; i++)
    {
        if (Array->objects[i])
            uacpi_object_unref(Array->objects[i]);
    }

    ExFreePoolWithTag(Array->objects, UACPINT_POOL_TAG);
    Array->objects = NULL;
    Array->count = 0;
}

static
ULONG
NTAPI
UacpiNtArgumentHeaderSize(
    _In_ BOOLEAN WideHeader)
{
    return WideHeader ? UACPINT_ARG_HEADER_V2 : UACPINT_ARG_HEADER_V1;
}

/* Header plus the data, which always takes at least a ULONG */
static
ULONG
NTAPI
UacpiNtArgumentSpan(
    _In_ ULONG HeaderSize,
    _In_ ULONG DataLength)
{
    return HeaderSize + max(DataLength, (ULONG)sizeof(ULONG));
}

static
VOID
NTAPI
UacpiNtReadArgumentHeader(
    _In_reads_bytes_(UACPINT_ARG_HEADER_V2) const UCHAR *Wire,
    _In_ BOOLEAN WideHeader,
    _Out_ PUSHORT Type,
    _Out_ PULONG DataLength)
{
    *Type = *(const USHORT UNALIGNED *)Wire;

    if (WideHeader)
        *DataLength = *(const ULONG UNALIGNED *)(Wire + 4);
    else
        *DataLength = *(const USHORT UNALIGNED *)(Wire + 2);
}

static
VOID
NTAPI
UacpiNtWriteArgumentHeader(
    _Out_writes_bytes_(UACPINT_ARG_HEADER_V2) PUCHAR Wire,
    _In_ BOOLEAN WideHeader,
    _In_ USHORT Type,
    _In_ ULONG DataLength)
{
    *(USHORT UNALIGNED *)Wire = Type;

    if (WideHeader)
    {
        *(USHORT UNALIGNED *)(Wire + 2) = 0;
        *(ULONG UNALIGNED *)(Wire + 4) = DataLength;
    }
    else
    {
        *(USHORT UNALIGNED *)(Wire + 2) = (USHORT)DataLength;
    }
}

/* Counts the elements of a PACKAGE_EX argument, a bad element is a type mismatch as on Windows */
static
NTSTATUS
NTAPI
UacpiNtCountPackageElements(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _In_ BOOLEAN WideHeader,
    _Out_ PULONG Count)
{
    ULONG HeaderSize = UacpiNtArgumentHeaderSize(WideHeader);
    ULONG DataLength;
    ULONG Offset = 0;
    ULONG Span;
    USHORT Type;

    *Count = 0;
    while (Offset < Length)
    {
        if (Length - Offset < HeaderSize)
            return STATUS_OBJECT_TYPE_MISMATCH;

        UacpiNtReadArgumentHeader(Data + Offset, WideHeader, &Type, &DataLength);
        if (Type > ACPI_METHOD_ARGUMENT_PACKAGE_EX || DataLength > Length)
            return STATUS_OBJECT_TYPE_MISMATCH;

        Span = UacpiNtArgumentSpan(HeaderSize, DataLength);
        if (Span > Length - Offset)
            return STATUS_OBJECT_TYPE_MISMATCH;

        (*Count)++;
        Offset += Span;
    }

    return STATUS_SUCCESS;
}

/*
 * One wire argument to one uACPI object. Consumed is the span it takes.
 * PACKAGE_EX is the only package; PACKAGE and unknown types reach AML as a
 * Buffer of their raw bytes, which is what _DSM Arg3 buffers rely on.
 */
static
NTSTATUS
NTAPI
UacpiNtArgumentToObject(
    _In_reads_bytes_(BytesAvailable) const UCHAR *Wire,
    _In_ ULONG BytesAvailable,
    _In_ PCUACPINT_EVAL_FORMAT Format,
    _In_ ULONG Depth,
    _Out_ uacpi_object **Object,
    _Out_ PULONG Consumed)
{
    ULONG HeaderSize = UacpiNtArgumentHeaderSize(Format->WideHeader);
    NTSTATUS Malformed = Depth ? STATUS_OBJECT_TYPE_MISMATCH : STATUS_INVALID_PARAMETER;
    uacpi_object_array Nested;
    uacpi_data_view View;
    const UCHAR *Data;
    ULONG ElementCount;
    ULONG DataLength;
    ULONG64 Value;
    NTSTATUS Status;
    USHORT Type;

    *Object = NULL;
    *Consumed = 0;

    if (BytesAvailable < HeaderSize)
        return Malformed;

    UacpiNtReadArgumentHeader(Wire, Format->WideHeader, &Type, &DataLength);
    if (DataLength > BytesAvailable - HeaderSize)
        return Malformed;

    Data = Wire + HeaderSize;
    *Consumed = min(UacpiNtArgumentSpan(HeaderSize, DataLength), BytesAvailable);

    switch (Type)
    {
        /* Only top level _EX integers carry more than a ULONG */
        case ACPI_METHOD_ARGUMENT_INTEGER:
            Value = 0;
            if (Depth == 0 && Format->WideInteger)
                RtlCopyMemory(&Value, Data, min(DataLength, (ULONG)sizeof(Value)));
            else
                RtlCopyMemory(&Value, Data, min(BytesAvailable - HeaderSize, (ULONG)sizeof(ULONG)));
            *Object = uacpi_object_create_integer(Value);
            break;

        /* uACPI adds the NUL when the caller left it off */
        case ACPI_METHOD_ARGUMENT_STRING:
            View.const_bytes = Data;
            View.length = DataLength;
            *Object = uacpi_object_create_string(View);
            break;

        case ACPI_METHOD_ARGUMENT_PACKAGE_EX:
            if (Depth >= UACPINT_EVAL_MAX_DEPTH)
                return STATUS_INVALID_PARAMETER;

            /* Empty, or room for at least one element header and its ULONG */
            if (DataLength != 0 && DataLength < HeaderSize + sizeof(ULONG))
                return STATUS_INVALID_PARAMETER;

            Status = UacpiNtCountPackageElements(Data, DataLength, Format->WideHeader, &ElementCount);
            if (!NT_SUCCESS(Status))
                return Status;

            Status = UacpiNtArgumentsToObjects(Data, ElementCount, DataLength, Format, Depth + 1, &Nested);
            if (!NT_SUCCESS(Status))
                return Status;

            /* The package takes its own references */
            *Object = uacpi_object_create_package(Nested);
            UacpiNtFreeObjectArray(&Nested);
            break;

        default:
            if (Depth && Type > ACPI_METHOD_ARGUMENT_PACKAGE_EX)
                return STATUS_OBJECT_TYPE_MISMATCH;

            View.const_bytes = Data;
            View.length = DataLength;
            *Object = uacpi_object_create_buffer(View);
            break;
    }

    return *Object ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

static
NTSTATUS
NTAPI
UacpiNtArgumentsToObjects(
    _In_reads_bytes_(BytesAvailable) const UCHAR *First,
    _In_ ULONG Count,
    _In_ ULONG BytesAvailable,
    _In_ PCUACPINT_EVAL_FORMAT Format,
    _In_ ULONG Depth,
    _Out_ uacpi_object_array *Array)
{
    const UCHAR *Wire = First;
    ULONG Consumed;
    NTSTATUS Status;
    ULONG i;

    Array->objects = NULL;
    Array->count = 0;

    if (Count == 0)
        return STATUS_SUCCESS;

    /* Every argument takes at least its header */
    if (Count > BytesAvailable / UacpiNtArgumentHeaderSize(Format->WideHeader))
        return STATUS_INVALID_PARAMETER;

    Status = UacpiNtAllocateObjectArray(Array, Count);
    if (!NT_SUCCESS(Status))
        return Status;

    for (i = 0; i < Count; i++)
    {
        Status = UacpiNtArgumentToObject(Wire, BytesAvailable, Format, Depth, &Array->objects[i],
                                         &Consumed);
        if (!NT_SUCCESS(Status))
        {
            UacpiNtFreeObjectArray(Array);
            return Status;
        }

        BytesAvailable -= Consumed;
        Wire += Consumed;
    }

    return STATUS_SUCCESS;
}

/* Reply layout per request code: V2 codes use wide headers, _EX codes 64 bit integers */
static
VOID
NTAPI
UacpiNtReplyFormat(
    _In_ ULONG IoControlCode,
    _Out_ PUACPINT_EVAL_FORMAT Format)
{
    Format->WideHeader = (IoControlCode == IOCTL_ACPI_EVAL_METHOD_V2 ||
                          IoControlCode == IOCTL_ACPI_ASYNC_EVAL_METHOD_V2 ||
                          IoControlCode == IOCTL_ACPI_EVAL_METHOD_V2_EX ||
                          IoControlCode == IOCTL_ACPI_ASYNC_EVAL_METHOD_V2_EX);

    Format->WideInteger = (IoControlCode == IOCTL_ACPI_EVAL_METHOD_EX ||
                           IoControlCode == IOCTL_ACPI_ASYNC_EVAL_METHOD_EX ||
                           IoControlCode == IOCTL_ACPI_EVAL_METHOD_V2_EX ||
                           IoControlCode == IOCTL_ACPI_ASYNC_EVAL_METHOD_V2_EX);
}

/* Smallest reply buffer a caller may pass, the header and one ULONG argument */
static
ULONG
NTAPI
UacpiNtReplyMinimum(
    _In_ PCUACPINT_EVAL_FORMAT Format)
{
    return UACPINT_EVAL_OUTPUT_HEADER + UacpiNtArgumentHeaderSize(Format->WideHeader) + sizeof(ULONG);
}

/* uACPI strings normally carry their NUL in the length, the wire string always ends in exactly one */
static
ULONG
NTAPI
UacpiNtStringWireLength(
    _In_ const uacpi_data_view *View)
{
    if (View->length && View->const_text[View->length - 1] == ANSI_NULL)
        return (ULONG)View->length;

    return (ULONG)View->length + 1;
}

/* Wire size of an object once serialized */
static
NTSTATUS
NTAPI
UacpiNtObjectWireSize(
    _In_ uacpi_object *Object,
    _In_ ULONG Depth,
    _In_ PCUACPINT_EVAL_FORMAT Format,
    _Out_ PULONG Size)
{
    ULONG HeaderSize = UacpiNtArgumentHeaderSize(Format->WideHeader);
    ULONG Limit = Format->WideHeader ? MAXULONG - HeaderSize - sizeof(ULONG) : MAXUSHORT;
    uacpi_object_array Package;
    uacpi_data_view View;
    ULONG ElementSize;
    NTSTATUS Status;
    ULONG64 Total;
    uacpi_size i;

    *Size = 0;

    switch (uacpi_object_get_type(Object))
    {
        case UACPI_OBJECT_INTEGER:
            *Size = UacpiNtArgumentSpan(HeaderSize, Format->WideInteger ? sizeof(ULONG64) : sizeof(ULONG));
            return STATUS_SUCCESS;

        case UACPI_OBJECT_STRING:
            if (uacpi_unlikely_error(uacpi_object_get_string(Object, &View)))
                return STATUS_UNSUCCESSFUL;
            if (View.length >= Limit)
                return STATUS_ACPI_INVALID_DATA;
            *Size = UacpiNtArgumentSpan(HeaderSize, UacpiNtStringWireLength(&View));
            return STATUS_SUCCESS;

        case UACPI_OBJECT_BUFFER:
            if (uacpi_unlikely_error(uacpi_object_get_buffer(Object, &View)))
                return STATUS_UNSUCCESSFUL;
            if (View.length > Limit)
                return STATUS_ACPI_INVALID_DATA;
            *Size = UacpiNtArgumentSpan(HeaderSize, (ULONG)View.length);
            return STATUS_SUCCESS;

        case UACPI_OBJECT_PACKAGE:
            if (Depth >= UACPINT_EVAL_MAX_DEPTH)
                return STATUS_INVALID_PARAMETER;
            if (uacpi_unlikely_error(uacpi_object_get_package(Object, &Package)))
                return STATUS_UNSUCCESSFUL;

            Total = 0;
            for (i = 0; i < Package.count; i++)
            {
                Status = UacpiNtObjectWireSize(Package.objects[i], Depth + 1, Format, &ElementSize);
                if (!NT_SUCCESS(Status))
                    return Status;
                Total += ElementSize;
            }

            if (Total > Limit)
                return STATUS_ACPI_INVALID_DATA;
            *Size = UacpiNtArgumentSpan(HeaderSize, (ULONG)Total);
            return STATUS_SUCCESS;

        /* Fields, mutexes and the like */
        default:
            return STATUS_ACPI_INVALID_DATA;
    }
}

/* Serializes Object, which UacpiNtObjectWireSize already sized and validated */
static
NTSTATUS
NTAPI
UacpiNtObjectToArgument(
    _In_ uacpi_object *Object,
    _In_ PCUACPINT_EVAL_FORMAT Format,
    _Out_ PUCHAR Wire,
    _Out_ PULONG Written)
{
    ULONG HeaderSize = UacpiNtArgumentHeaderSize(Format->WideHeader);
    PUCHAR Data = Wire + HeaderSize;
    uacpi_object_array Package;
    uacpi_data_view View;
    uacpi_u64 Value = 0;
    ULONG ElementSize;
    ULONG DataLength;
    NTSTATUS Status;
    USHORT Type;
    uacpi_size i;

    *Written = 0;

    switch (uacpi_object_get_type(Object))
    {
        case UACPI_OBJECT_INTEGER:
            (VOID)uacpi_object_get_integer(Object, &Value);
            Type = ACPI_METHOD_ARGUMENT_INTEGER;
            DataLength = Format->WideInteger ? sizeof(ULONG64) : sizeof(ULONG);
            RtlCopyMemory(Data, &Value, DataLength);
            break;

        case UACPI_OBJECT_STRING:
            if (uacpi_unlikely_error(uacpi_object_get_string(Object, &View)))
                return STATUS_UNSUCCESSFUL;
            Type = ACPI_METHOD_ARGUMENT_STRING;
            DataLength = UacpiNtStringWireLength(&View);
            RtlCopyMemory(Data, View.const_bytes, View.length);
            Data[DataLength - 1] = '\0';
            break;

        case UACPI_OBJECT_BUFFER:
            if (uacpi_unlikely_error(uacpi_object_get_buffer(Object, &View)))
                return STATUS_UNSUCCESSFUL;
            Type = ACPI_METHOD_ARGUMENT_BUFFER;
            DataLength = (ULONG)View.length;
            RtlCopyMemory(Data, View.const_bytes, View.length);
            break;

        /* Windows tags nested result packages with the plain PACKAGE type */
        case UACPI_OBJECT_PACKAGE:
            if (uacpi_unlikely_error(uacpi_object_get_package(Object, &Package)))
                return STATUS_UNSUCCESSFUL;

            DataLength = 0;
            for (i = 0; i < Package.count; i++)
            {
                Status = UacpiNtObjectToArgument(Package.objects[i], Format, Data + DataLength, &ElementSize);
                if (!NT_SUCCESS(Status))
                    return Status;
                DataLength += ElementSize;
            }
            Type = ACPI_METHOD_ARGUMENT_PACKAGE;
            break;

        default:
            return STATUS_ACPI_INVALID_DATA;
    }

    UacpiNtWriteArgumentHeader(Wire, Format->WideHeader, Type, DataLength);

    /* Short data still occupies a ULONG */
    if (DataLength < sizeof(ULONG))
        RtlZeroMemory(Data + DataLength, sizeof(ULONG) - DataLength);

    *Written = UacpiNtArgumentSpan(HeaderSize, DataLength);
    return STATUS_SUCCESS;
}

/* StringLength must fit in what follows the header, the NUL is optional */
static
BOOLEAN
NTAPI
UacpiNtStringArgumentValid(
    _In_ ULONG Available,
    _In_ ULONG StringLength)
{
    return StringLength <= Available;
}

/* Wraps a single created object into Args */
static
NTSTATUS
NTAPI
UacpiNtSingleArgument(
    _In_opt_ uacpi_object *Object,
    _Out_ uacpi_object_array *Args)
{
    NTSTATUS Status;

    Status = UacpiNtAllocateObjectArray(Args, 1);
    if (!NT_SUCCESS(Status))
    {
        if (Object)
            uacpi_object_unref(Object);
        return Status;
    }

    Args->objects[0] = Object;
    return Object ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

static
uacpi_object *
NTAPI
UacpiNtCreateStringArgument(
    _In_reads_bytes_(Length) const UCHAR *Text,
    _In_ ULONG Length)
{
    uacpi_data_view View;

    View.const_bytes = Text;
    View.length = Length;
    return uacpi_object_create_string(View);
}

/*
 * Decodes an eval input buffer into a method path and its arguments.
 * V1 and V2 share the request layouts, only the argument headers differ.
 */
static
NTSTATUS
NTAPI
UacpiNtDecodeEvalInput(
    _In_reads_bytes_(InputLength) PVOID Input,
    _In_ ULONG InputLength,
    _Out_writes_z_(UACPINT_EVAL_PATH_LENGTH) PCHAR Path,
    _Inout_ uacpi_object_array *Args)
{
    PACPI_EVAL_INPUT_BUFFER_SIMPLE_INTEGER_EX IntegerEx;
    PACPI_EVAL_INPUT_BUFFER_SIMPLE_STRING_EX StringEx;
    PACPI_EVAL_INPUT_BUFFER_COMPLEX_EX ComplexEx;
    PACPI_EVAL_INPUT_BUFFER_SIMPLE_INTEGER Integer;
    PACPI_EVAL_INPUT_BUFFER_SIMPLE_STRING String;
    PACPI_EVAL_INPUT_BUFFER_COMPLEX Complex;
    PACPI_EVAL_INPUT_BUFFER_EX PlainEx;
    PACPI_EVAL_INPUT_BUFFER Plain;
    UACPINT_EVAL_FORMAT Format;
    ULONG Offset;

    Path[0] = ANSI_NULL;

    if (InputLength < sizeof(ULONG))
        return STATUS_INVALID_PARAMETER;

    /* The original names are four characters, the _EX ones are NUL terminated paths */
    switch (*(ULONG UNALIGNED *)Input)
    {
        case ACPI_EVAL_INPUT_BUFFER_SIGNATURE:
        case UACPINT_EVAL_INPUT_SIGNATURE_V2:
            Plain = Input;
            if (InputLength < sizeof(*Plain))
                return STATUS_INVALID_PARAMETER;
            RtlCopyMemory(Path, Plain->MethodName, sizeof(Plain->MethodName));
            Path[sizeof(Plain->MethodName)] = ANSI_NULL;
            return STATUS_SUCCESS;

        case ACPI_EVAL_INPUT_BUFFER_SIMPLE_INTEGER_SIGNATURE:
        case UACPINT_EVAL_INPUT_SIMPLE_INTEGER_SIGNATURE_V2:
            Integer = Input;
            if (InputLength < sizeof(*Integer))
                return STATUS_INVALID_PARAMETER;
            RtlCopyMemory(Path, Integer->MethodName, sizeof(Integer->MethodName));
            Path[sizeof(Integer->MethodName)] = ANSI_NULL;
            return UacpiNtSingleArgument(uacpi_object_create_integer(Integer->IntegerArgument),
                                         Args);

        case ACPI_EVAL_INPUT_BUFFER_SIMPLE_STRING_SIGNATURE:
        case UACPINT_EVAL_INPUT_SIMPLE_STRING_SIGNATURE_V2:
            String = Input;
            Offset = FIELD_OFFSET(ACPI_EVAL_INPUT_BUFFER_SIMPLE_STRING, String);
            if (InputLength < Offset ||
                !UacpiNtStringArgumentValid(InputLength - Offset, String->StringLength))
            {
                return STATUS_INVALID_PARAMETER;
            }
            RtlCopyMemory(Path, String->MethodName, sizeof(String->MethodName));
            Path[sizeof(String->MethodName)] = ANSI_NULL;
            return UacpiNtSingleArgument(UacpiNtCreateStringArgument(String->String, String->StringLength),
                                         Args);

        /* Windows ignores Size, the arguments are bounded by the buffer itself */
        case ACPI_EVAL_INPUT_BUFFER_COMPLEX_SIGNATURE:
        case UACPINT_EVAL_INPUT_COMPLEX_SIGNATURE_V2:
            Complex = Input;
            Offset = FIELD_OFFSET(ACPI_EVAL_INPUT_BUFFER_COMPLEX, Argument);
            if (InputLength < Offset)
                return STATUS_INVALID_PARAMETER;
            RtlCopyMemory(Path, Complex->MethodName, sizeof(Complex->MethodName));
            Path[sizeof(Complex->MethodName)] = ANSI_NULL;
            Format.WideHeader = (Complex->Signature == UACPINT_EVAL_INPUT_COMPLEX_SIGNATURE_V2);
            Format.WideInteger = FALSE;
            return UacpiNtArgumentsToObjects((const UCHAR *)Complex + Offset,
                                             Complex->ArgumentCount,
                                             InputLength - Offset,
                                             &Format,
                                             0,
                                             Args);

        case ACPI_EVAL_INPUT_BUFFER_SIGNATURE_EX:
        case UACPINT_EVAL_INPUT_SIGNATURE_V2_EX:
            PlainEx = Input;
            if (InputLength < sizeof(*PlainEx))
                return STATUS_INVALID_PARAMETER;
            RtlStringCbCopyNA(Path, UACPINT_EVAL_PATH_LENGTH, PlainEx->MethodName,
                              sizeof(PlainEx->MethodName));
            return STATUS_SUCCESS;

        case ACPI_EVAL_INPUT_BUFFER_SIMPLE_INTEGER_SIGNATURE_EX:
        case UACPINT_EVAL_INPUT_SIMPLE_INTEGER_SIGNATURE_V2_EX:
            IntegerEx = Input;
            if (InputLength < sizeof(*IntegerEx))
                return STATUS_INVALID_PARAMETER;
            RtlStringCbCopyNA(Path, UACPINT_EVAL_PATH_LENGTH, IntegerEx->MethodName,
                              sizeof(IntegerEx->MethodName));
            return UacpiNtSingleArgument(uacpi_object_create_integer(IntegerEx->IntegerArgument),
                                         Args);

        case ACPI_EVAL_INPUT_BUFFER_SIMPLE_STRING_SIGNATURE_EX:
        case UACPINT_EVAL_INPUT_SIMPLE_STRING_SIGNATURE_V2_EX:
            StringEx = Input;
            Offset = FIELD_OFFSET(ACPI_EVAL_INPUT_BUFFER_SIMPLE_STRING_EX, String);
            if (InputLength < Offset ||
                !UacpiNtStringArgumentValid(InputLength - Offset, StringEx->StringLength))
            {
                return STATUS_INVALID_PARAMETER;
            }
            RtlStringCbCopyNA(Path, UACPINT_EVAL_PATH_LENGTH, StringEx->MethodName,
                              sizeof(StringEx->MethodName));
            return UacpiNtSingleArgument(UacpiNtCreateStringArgument(StringEx->String, StringEx->StringLength),
                                         Args);

        case ACPI_EVAL_INPUT_BUFFER_COMPLEX_SIGNATURE_EX:
        case UACPINT_EVAL_INPUT_COMPLEX_SIGNATURE_V2_EX:
            ComplexEx = Input;
            Offset = FIELD_OFFSET(ACPI_EVAL_INPUT_BUFFER_COMPLEX_EX, Argument);
            if (InputLength < Offset)
                return STATUS_INVALID_PARAMETER;
            RtlStringCbCopyNA(Path, UACPINT_EVAL_PATH_LENGTH, ComplexEx->MethodName,
                              sizeof(ComplexEx->MethodName));
            Format.WideHeader = (ComplexEx->Signature == UACPINT_EVAL_INPUT_COMPLEX_SIGNATURE_V2_EX);
            Format.WideInteger = TRUE;
            return UacpiNtArgumentsToObjects((const UCHAR *)ComplexEx + Offset,
                                             ComplexEx->ArgumentCount,
                                             InputLength - Offset,
                                             &Format,
                                             0,
                                             Args);

        default:
            return STATUS_INVALID_PARAMETER_1;
    }
}

/*
 * Serializes a method result, a top level package becomes one argument per element.
 * Length never drops below the reply minimum, and a short buffer still gets the header.
 */
static
NTSTATUS
NTAPI
UacpiNtWriteEvalOutput(
    _In_ uacpi_object *Result,
    _In_ PCUACPINT_EVAL_FORMAT Format,
    _Out_writes_bytes_opt_(OutputLength) PVOID Output,
    _In_ ULONG OutputLength,
    _Out_ PULONG_PTR Information)
{
    PACPI_EVAL_OUTPUT_BUFFER OutputBuffer = Output;
    ULONG Minimum = UacpiNtReplyMinimum(Format);
    uacpi_object_array Package;
    uacpi_object **Objects;
    ULONG64 Required;
    NTSTATUS Status;
    PUCHAR Wire;
    ULONG Depth;
    ULONG Count;
    ULONG Size;
    ULONG i;

    *Information = 0;

    /* No reply buffer, the caller only wanted the method run */
    if (!OutputBuffer || OutputLength == 0)
        return STATUS_SUCCESS;

    if (uacpi_object_get_type(Result) == UACPI_OBJECT_PACKAGE &&
        uacpi_likely_success(uacpi_object_get_package(Result, &Package)))
    {
        Objects = Package.objects;
        Count = (ULONG)Package.count;
        Depth = 1;
    }
    else
    {
        Objects = &Result;
        Count = 1;
        Depth = 0;
    }

    Required = UACPINT_EVAL_OUTPUT_HEADER;
    for (i = 0; i < Count; i++)
    {
        Status = UacpiNtObjectWireSize(Objects[i], Depth, Format, &Size);
        if (!NT_SUCCESS(Status))
            return Status;
        Required += Size;
    }

    if (Required > MAXULONG)
        return STATUS_ACPI_INVALID_DATA;
    if (Required < Minimum)
        Required = Minimum;

    /* Two pass callers size their buffer from Length */
    if (OutputLength < Required)
    {
        if (OutputLength < Minimum)
            return STATUS_BUFFER_TOO_SMALL;

        OutputBuffer->Signature = Format->WideHeader ? UACPINT_EVAL_OUTPUT_SIGNATURE_V2
                                                     : ACPI_EVAL_OUTPUT_BUFFER_SIGNATURE;
        OutputBuffer->Length = (ULONG)Required;
        OutputBuffer->Count = Count;
        *Information = Minimum;
        return STATUS_BUFFER_OVERFLOW;
    }

    OutputBuffer->Signature = Format->WideHeader ? UACPINT_EVAL_OUTPUT_SIGNATURE_V2
                                                 : ACPI_EVAL_OUTPUT_BUFFER_SIGNATURE;
    OutputBuffer->Length = (ULONG)Required;
    OutputBuffer->Count = Count;

    Wire = (PUCHAR)OutputBuffer + UACPINT_EVAL_OUTPUT_HEADER;
    for (i = 0; i < Count; i++)
    {
        Status = UacpiNtObjectToArgument(Objects[i], Format, Wire, &Size);
        if (!NT_SUCCESS(Status))
            return Status;
        Wire += Size;
    }

    *Information = (ULONG)Required;
    return STATUS_SUCCESS;
}

/* Runs an eval IOCTL, all of them are METHOD_BUFFERED with one SystemBuffer both ways */
static
NTSTATUS
NTAPI
UacpiNtEvaluate(
    _In_opt_ uacpi_namespace_node *Node,
    _In_z_ const char *TraceName,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    uacpi_object_array Args = { 0 };
    CHAR Path[UACPINT_EVAL_PATH_LENGTH];
    ULONG InputLength = IoStack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputLength = IoStack->Parameters.DeviceIoControl.OutputBufferLength;
    uacpi_object *Result = NULL;
    ULONG_PTR Information = 0;
    UACPINT_EVAL_FORMAT Reply;
    uacpi_status UacpiStatus;
    NTSTATUS Status;
    SIZE_T Length;

    UacpiNtReplyFormat(IoStack->Parameters.DeviceIoControl.IoControlCode, &Reply);

    if (!Node || !GlobalAcpiFdo || !GlobalAcpiFdo->InterpreterReady)
    {
        Status = STATUS_DEVICE_NOT_READY;
    }
    else if (InputLength < sizeof(ACPI_EVAL_INPUT_BUFFER))
    {
        Status = STATUS_INFO_LENGTH_MISMATCH;
    }
    /* A reply buffer is either absent or holds at least one argument */
    else if (OutputLength != 0 && OutputLength < UacpiNtReplyMinimum(&Reply))
    {
        Status = STATUS_BUFFER_TOO_SMALL;
    }
    else
    {
        Status = UacpiNtDecodeEvalInput(Buffer, InputLength, Path, &Args);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("EVAL on %s rejected, signature 0x%08lx, %lu bytes in, status 0x%lx\n",
                    TraceName, *(ULONG UNALIGNED *)Buffer, InputLength, Status);
        }
    }

    if (NT_SUCCESS(Status))
    {
        /* Four character names may be padded with spaces */
        Length = strlen(Path);
        while (Length > 0 && Path[Length - 1] == ' ')
            Path[--Length] = ANSI_NULL;

        /* qcpep loads its device data through PEP0, show what it reads */
        if (strstr(TraceName, "PEP"))
        {
            DPRINT("EVAL %s on %s, ioctl 0x%lx, %lu bytes, thread %p\n",
                    Path,
                    TraceName,
                    IoStack->Parameters.DeviceIoControl.IoControlCode,
                    IoStack->Parameters.DeviceIoControl.OutputBufferLength,
                    PsGetCurrentThreadId());
        }
        else
        {
            DPRINT("EVAL %s on %s\n", Path, TraceName);
        }
        UacpiStatus = uacpi_eval(Node, Path, Args.count ? &Args : NULL, &Result);
        if (uacpi_unlikely_error(UacpiStatus))
        {
            if (UacpiStatus == UACPI_STATUS_NOT_FOUND)
            {
                DPRINT("EVAL %s on %s: not found\n", Path, TraceName);
                Status = STATUS_OBJECT_NAME_NOT_FOUND;
            }
            else
            {
                DPRINT1("EVAL %s on %s failed: %s\n", Path, TraceName,
                        uacpi_status_to_string(UacpiStatus));
                Status = STATUS_UNSUCCESSFUL;
            }
        }
        else if (Result)
        {
            Status = UacpiNtWriteEvalOutput(Result, &Reply, Buffer, OutputLength, &Information);
            if (!NT_SUCCESS(Status) && Status != STATUS_BUFFER_OVERFLOW)
            {
                DPRINT1("EVAL %s on %s: %s result not returned, 0x%08lx\n", Path, TraceName,
                        uacpi_object_type_to_string(uacpi_object_get_type(Result)), Status);
            }
        }

        /* The modem subsystem driver rejects an answer it does not like with nothing in its log */
        if (strstr(TraceName, "AMSS") || strstr(TraceName, "GPU0"))
        {
            DPRINT1("EVAL %s on %s, ioctl 0x%lx: %s, status 0x%08lx, %s result, %lu of %lu bytes\n",
                    Path, TraceName,
                    IoStack->Parameters.DeviceIoControl.IoControlCode,
                    uacpi_status_to_string(UacpiStatus), Status,
                    Result ? uacpi_object_type_to_string(uacpi_object_get_type(Result)) : "no",
                    (ULONG)Information,
                    IoStack->Parameters.DeviceIoControl.OutputBufferLength);
        }
    }

    if (Result)
        uacpi_object_unref(Result);
    UacpiNtFreeObjectArray(&Args);

    Irp->IoStatus.Information = Information;
    return Status;
}

static
VOID
NTAPI
UacpiNtEvalWorker(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context)
{
    PUACPINT_EVAL_WORK Work = Context;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);

    Status = UacpiNtEvaluate(Work->Node, Work->Name, Work->Irp);
    UacpiNtCompleteIrp(Work->Irp, Status, Work->Irp->IoStatus.Information);

    IoFreeWorkItem(Work->WorkItem);
    ExFreePoolWithTag(Work, UACPINT_POOL_TAG);
}

/* AML only runs at PASSIVE_LEVEL, so a work item takes the IRP */
static
NTSTATUS
NTAPI
UacpiNtQueueEvaluation(
    _In_ uacpi_namespace_node *Node,
    _In_z_ const char *Name,
    _In_ PDEVICE_OBJECT Self,
    _Inout_ PIRP Irp)
{
    PUACPINT_EVAL_WORK Work;

    Work = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Work), UACPINT_POOL_TAG);
    if (!Work)
        return UacpiNtCompleteIrp(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);

    Work->WorkItem = IoAllocateWorkItem(Self);
    if (!Work->WorkItem)
    {
        ExFreePoolWithTag(Work, UACPINT_POOL_TAG);
        return UacpiNtCompleteIrp(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    }

    Work->Node = Node;
    RtlStringCbCopyA(Work->Name, sizeof(Work->Name), Name);
    Work->Irp = Irp;

    IoMarkIrpPending(Irp);
    IoQueueWorkItem(Work->WorkItem, UacpiNtEvalWorker, DelayedWorkQueue, Work);
    return STATUS_PENDING;
}

/* Only the instance name is reported, a short buffer gets the size and OVERFLOW */
static
NTSTATUS
NTAPI
UacpiNtGetDeviceInformation(
    _In_opt_ uacpi_namespace_node *Node,
    _In_z_ const char *TraceName,
    _In_ PIRP Irp,
    _Out_ PULONG_PTR Information)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PACPI_DEVICE_INFORMATION_OUTPUT_BUFFER Info = Irp->AssociatedIrp.SystemBuffer;
    ULONG OutputLength = IoStack->Parameters.DeviceIoControl.OutputBufferLength;
    CHAR Instance[UACPINT_NODE_NAME_LENGTH];
    ULONG Needed;

    *Information = 0;

    if (!Node)
        return STATUS_INVALID_DEVICE_REQUEST;

    UacpiNtCopyNodeName(Node, Instance);

    Needed = sizeof(*Info) + sizeof(Instance);
    if (OutputLength < Needed)
    {
        /* Only report the size when Signature and Size fit */
        if (OutputLength >= RTL_SIZEOF_THROUGH_FIELD(ACPI_DEVICE_INFORMATION_OUTPUT_BUFFER, Size))
        {
            Info->Size = (USHORT)Needed;
            *Information = RTL_SIZEOF_THROUGH_FIELD(ACPI_DEVICE_INFORMATION_OUTPUT_BUFFER, Size);
        }

        DPRINT("%s: device information needs %lu bytes, got %lu\n", TraceName, Needed,
               OutputLength);
        return STATUS_BUFFER_OVERFLOW;
    }

    RtlZeroMemory(Info, Needed);
    Info->Signature = IOCTL_ACPI_GET_DEVICE_INFORMATION_SIGNATURE;
    Info->Size = (USHORT)Needed;
    Info->Revision = 1;
    Info->InstanceIdOffset = (USHORT)sizeof(*Info);
    Info->InstanceIdLength = (USHORT)sizeof(Instance);
    RtlCopyMemory((PUCHAR)Info + Info->InstanceIdOffset, Instance, sizeof(Instance));

    *Information = Needed;
    DPRINT("%s: device information instance '%s'\n", TraceName, Instance);
    return STATUS_SUCCESS;
}

/* There is no _DSD support, so every property is reported missing */
static
NTSTATUS
NTAPI
UacpiNtGetDeviceSpecificData(
    _In_opt_ uacpi_namespace_node *Node,
    _In_z_ const char *TraceName,
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PACPI_GET_DEVICE_SPECIFIC_DATA Request = Irp->AssociatedIrp.SystemBuffer;

    if (!Node)
        return STATUS_INVALID_DEVICE_REQUEST;

    if (IoStack->Parameters.DeviceIoControl.InputBufferLength <
        (ULONG)FIELD_OFFSET(ACPI_GET_DEVICE_SPECIFIC_DATA, PropertyName))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (!Request || Request->Signature != IOCTL_ACPI_GET_DEVICE_SPECIFIC_DATA_SIGNATURE)
        return STATUS_INVALID_PARAMETER;

    DPRINT("%s: device specific data requested, no _DSD support\n", TraceName);
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

/* Absolute namespace path as a NUL terminated WCHAR string */
static
NTSTATUS
NTAPI
UacpiNtQueryBiosName(
    _In_opt_ uacpi_namespace_node *Node,
    _In_z_ const char *TraceName,
    _In_ PIRP Irp,
    _Out_ PULONG_PTR Information)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    const uacpi_char *AbsolutePath;
    UNICODE_STRING WidePath;
    ANSI_STRING AnsiPath;
    NTSTATUS Status;
    USHORT Required;

    *Information = 0;

    if (!Node)
        return STATUS_INVALID_DEVICE_REQUEST;

    AbsolutePath = uacpi_namespace_node_generate_absolute_path(Node);
    if (!AbsolutePath)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlInitAnsiString(&AnsiPath, AbsolutePath);

    /* The size already counts the terminator */
    Required = (USHORT)RtlAnsiStringToUnicodeSize(&AnsiPath);
    if (IoStack->Parameters.DeviceIoControl.OutputBufferLength < Required)
    {
        uacpi_free_absolute_path(AbsolutePath);
        return STATUS_BUFFER_TOO_SMALL;
    }

    WidePath.Buffer = Irp->AssociatedIrp.SystemBuffer;
    WidePath.Length = 0;
    WidePath.MaximumLength = Required;

    Status = RtlAnsiStringToUnicodeString(&WidePath, &AnsiPath, FALSE);
    uacpi_free_absolute_path(AbsolutePath);
    if (!NT_SUCCESS(Status))
        return Status;

    *Information = WidePath.Length + sizeof(WCHAR);
    DPRINT("%s: BIOS name %wZ\n", TraceName, &WidePath);
    return STATUS_SUCCESS;
}

/*
 * Absolute path with the leading backslash. Without the padded flag every
 * name segment loses its trailing underscores, "\_SB_.XHC_" becomes "\_SB.XHC".
 */
static
NTSTATUS
NTAPI
UacpiNtQueryNamespacePath(
    _In_opt_ uacpi_namespace_node *Node,
    _In_z_ const char *TraceName,
    _In_ PIRP Irp,
    _Out_ PULONG_PTR Information)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PUACPINT_NAMESPACE_PATH_REQUEST Request = Irp->AssociatedIrp.SystemBuffer;
    const uacpi_char *AbsolutePath;
    PCHAR Path;
    UNICODE_STRING WidePath;
    ANSI_STRING AnsiPath;
    SIZE_T Source;
    SIZE_T Length = 0;
    SIZE_T SegmentStart = 0;
    ULONG Required;
    NTSTATUS Status;

    *Information = 0;

    if (IoStack->Parameters.DeviceIoControl.InputBufferLength < sizeof(*Request))
        return STATUS_INFO_LENGTH_MISMATCH;

    if (Request->Signature != UACPINT_NAMESPACE_PATH_SIGNATURE ||
        (Request->Flags & ~UACPINT_NAMESPACE_PATH_PADDED) != 0)
    {
        return STATUS_INVALID_PARAMETER_1;
    }

    if (!Node)
        return STATUS_NO_SUCH_DEVICE;

    AbsolutePath = uacpi_namespace_node_generate_absolute_path(Node);
    if (!AbsolutePath)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* Trimming only shortens the path, so its own length bounds the result */
    Path = ExAllocatePoolWithTag(NonPagedPool, strlen(AbsolutePath) + 1, UACPINT_POOL_TAG);
    if (!Path)
    {
        uacpi_free_absolute_path(AbsolutePath);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    for (Source = 0; AbsolutePath[Source] != '\0'; Source++)
    {
        if (AbsolutePath[Source] == '.')
            SegmentStart = Length + 1;

        Path[Length++] = AbsolutePath[Source];

        /* Trim at each separator and at the end, a segment keeps at least one character */
        if (!(Request->Flags & UACPINT_NAMESPACE_PATH_PADDED) &&
            (AbsolutePath[Source + 1] == '.' || AbsolutePath[Source + 1] == '\0'))
        {
            while (Length > SegmentStart + 1 && Path[Length - 1] == '_')
                Length--;
        }
    }
    Path[Length] = '\0';
    uacpi_free_absolute_path(AbsolutePath);

    Status = RtlInitAnsiStringEx(&AnsiPath, Path);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Path, UACPINT_POOL_TAG);
        return STATUS_NAME_TOO_LONG;
    }

    Required = RtlAnsiStringToUnicodeSize(&AnsiPath);
    if (Required > MAXUSHORT)
    {
        Status = STATUS_NAME_TOO_LONG;
    }
    else if (IoStack->Parameters.DeviceIoControl.OutputBufferLength < Required)
    {
        Status = STATUS_BUFFER_TOO_SMALL;
    }
    else
    {
        WidePath.Buffer = Irp->AssociatedIrp.SystemBuffer;
        WidePath.Length = 0;
        WidePath.MaximumLength = (USHORT)Required;

        Status = RtlAnsiStringToUnicodeString(&WidePath, &AnsiPath, FALSE);
    }

    ExFreePoolWithTag(Path, UACPINT_POOL_TAG);
    if (!NT_SUCCESS(Status))
        return Status;

    *Information = WidePath.Length + sizeof(WCHAR);
    DPRINT("%s: namespace path %wZ\n", TraceName, &WidePath);
    return STATUS_SUCCESS;
}

/* USB hubs skip ports that do not report ACPI_OBJECT_HAS_CHILDREN */
static
BOOLEAN
NTAPI
UacpiNtNodeHasChildren(
    _In_ uacpi_namespace_node *Node)
{
    uacpi_namespace_node *Child = UACPI_NULL;

    return uacpi_likely_success(uacpi_namespace_node_next(Node, &Child)) && Child != UACPI_NULL;
}

/* What one IOCTL_ACPI_ENUM_CHILDREN walk collects, sized first and written on the second pass */
typedef struct _UACPINT_ENUM_WALK
{
    BOOLEAN ImmediateOnly;
    BOOLEAN Filtered;
    CHAR Filter[4];
    ULONG Count;
    ULONG Bytes;
    PUCHAR Cursor;
} UACPINT_ENUM_WALK, *PUACPINT_ENUM_WALK;

static
VOID
NTAPI
UacpiNtEnumAddNode(
    _Inout_ PUACPINT_ENUM_WALK Walk,
    _In_ uacpi_namespace_node *Node)
{
    PACPI_ENUM_CHILD Entry;
    const uacpi_char *Path;
    uacpi_object_name Name;
    ULONG Length;

    Name = uacpi_namespace_node_name(Node);
    if (Walk->Filtered && RtlCompareMemory(Name.text, Walk->Filter, sizeof(Walk->Filter)) != sizeof(Walk->Filter))
        return;

    /* Full path, \_SB_.DEV0 style */
    Path = uacpi_namespace_node_generate_absolute_path(Node);
    if (!Path)
        return;

    Length = (ULONG)strlen(Path) + 1;
    Walk->Count++;
    Walk->Bytes += FIELD_OFFSET(ACPI_ENUM_CHILD, Name) + Length;

    if (Walk->Cursor)
    {
        Entry = (PACPI_ENUM_CHILD)Walk->Cursor;
        Entry->Flags = UacpiNtNodeHasChildren(Node) ? ACPI_OBJECT_HAS_CHILDREN : 0;
        Entry->NameLength = Length;
        RtlCopyMemory(Entry->Name, Path, Length);
        Walk->Cursor = (PUCHAR)ACPI_ENUM_CHILD_NEXT(Entry);
    }

    uacpi_free_absolute_path(Path);
}

/* Preorder below Node, one level deep for IMMEDIATE_ONLY */
static
VOID
NTAPI
UacpiNtEnumWalk(
    _Inout_ PUACPINT_ENUM_WALK Walk,
    _In_ uacpi_namespace_node *Node)
{
    uacpi_namespace_node *Child = UACPI_NULL;

    while (uacpi_likely_success(uacpi_namespace_node_next(Node, &Child)) && Child)
    {
        UacpiNtEnumAddNode(Walk, Child);
        if (!Walk->ImmediateOnly)
            UacpiNtEnumWalk(Walk, Child);
    }
}

/**
 * @brief IOCTL_ACPI_ENUM_CHILDREN: the device itself, then its children or its whole subtree.
 *
 * @remarks Every object counts, not just devices, each one by its full path. A name
 * filter keeps the objects with that four character name, padded with underscores.
 */
static
NTSTATUS
NTAPI
UacpiNtEnumChildren(
    _In_opt_ uacpi_namespace_node *Node,
    _In_z_ const char *TraceName,
    _In_ PIRP Irp,
    _Out_ PULONG_PTR Information)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    ULONG InputLength = IoStack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputLength = IoStack->Parameters.DeviceIoControl.OutputBufferLength;
    PACPI_ENUM_CHILDREN_INPUT_BUFFER Request = Irp->AssociatedIrp.SystemBuffer;
    PACPI_ENUM_CHILDREN_OUTPUT_BUFFER Output = Irp->AssociatedIrp.SystemBuffer;
    UACPINT_ENUM_WALK Walk;
    ULONG Flags, NameLength, Needed, Index;

    *Information = 0;

    if (InputLength < FIELD_OFFSET(ACPI_ENUM_CHILDREN_INPUT_BUFFER, Name) + sizeof(ULONG))
        return STATUS_INFO_LENGTH_MISMATCH;

    if (OutputLength < sizeof(*Output))
        return STATUS_BUFFER_TOO_SMALL;

    if (!Node)
        return STATUS_INVALID_DEVICE_REQUEST;

    if (Request->Signature != ACPI_ENUM_CHILDREN_INPUT_BUFFER_SIGNATURE)
        return STATUS_INVALID_PARAMETER_1;

    Flags = Request->Flags;
    NameLength = Request->NameLength;
    if (((Flags & (ENUM_CHILDREN_IMMEDIATE_ONLY | ENUM_CHILDREN_MULTILEVEL)) ==
         (ENUM_CHILDREN_IMMEDIATE_ONLY | ENUM_CHILDREN_MULTILEVEL)) ||
        !(Flags & (ENUM_CHILDREN_IMMEDIATE_ONLY | ENUM_CHILDREN_MULTILEVEL | ENUM_CHILDREN_NAME_IS_FILTER)) ||
        ((Flags & ENUM_CHILDREN_NAME_IS_FILTER) && !NameLength))
    {
        DPRINT1("ENUM_CHILDREN rejected, flags 0x%lx name length %lu\n", Flags, NameLength);
        return STATUS_ACPI_INVALID_DATA;
    }

    RtlZeroMemory(&Walk, sizeof(Walk));
    Walk.ImmediateOnly = !!(Flags & ENUM_CHILDREN_IMMEDIATE_ONLY);

    /* The output overwrites the request, so the filter is taken first */
    if (NameLength)
    {
        if (NameLength > InputLength - FIELD_OFFSET(ACPI_ENUM_CHILDREN_INPUT_BUFFER, Name))
            return STATUS_INFO_LENGTH_MISMATCH;

        RtlFillMemory(Walk.Filter, sizeof(Walk.Filter), '_');
        for (Index = 0; Index < NameLength && Request->Name[Index]; Index++)
        {
            if (Index >= sizeof(Walk.Filter))
                return STATUS_OBJECT_NAME_INVALID;
            Walk.Filter[Index] = RtlUpperChar(Request->Name[Index]);
        }
        Walk.Filtered = TRUE;
    }

    UacpiNtEnumAddNode(&Walk, Node);
    UacpiNtEnumWalk(&Walk, Node);

    if (!Walk.Count)
        return STATUS_OBJECT_NAME_NOT_FOUND;

    Needed = FIELD_OFFSET(ACPI_ENUM_CHILDREN_OUTPUT_BUFFER, Children) + Walk.Bytes;
    if (OutputLength < Needed)
    {
        /* The size it takes goes back in NumberOfChildren */
        RtlZeroMemory(Output, sizeof(*Output));
        Output->Signature = ACPI_ENUM_CHILDREN_OUTPUT_BUFFER_SIGNATURE;
        Output->NumberOfChildren = Needed;
        *Information = sizeof(*Output);
        DPRINT("%s: %lu objects need %lu bytes, got %lu\n", TraceName, Walk.Count, Needed, OutputLength);
        return STATUS_BUFFER_OVERFLOW;
    }

    RtlZeroMemory(Output, Needed);
    Output->Signature = ACPI_ENUM_CHILDREN_OUTPUT_BUFFER_SIGNATURE;
    Output->NumberOfChildren = Walk.Count;

    Walk.Count = 0;
    Walk.Bytes = 0;
    Walk.Cursor = (PUCHAR)Output->Children;
    UacpiNtEnumAddNode(&Walk, Node);
    UacpiNtEnumWalk(&Walk, Node);

    /* The namespace cannot grow between the passes, it is only loaded at boot */
    ASSERT(Walk.Count == Output->NumberOfChildren);

    *Information = Needed;
    DPRINT("%s: %lu objects, %lu bytes\n", TraceName, Walk.Count, Needed);
    return STATUS_SUCCESS;
}

/* uACPI owns the FACS protocol, so the global lock goes straight to it */
static
NTSTATUS
NTAPI
UacpiNtManipulateGlobalLock(
    _In_ BOOLEAN Acquire,
    _In_z_ const char *TraceName,
    _In_ PIRP Irp)
{
    static uacpi_u32 Sequence;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    uacpi_status UacpiStatus;

    if (IoStack->Parameters.DeviceIoControl.InputBufferLength < sizeof(ULONG))
        return STATUS_INVALID_PARAMETER;

    if (!Irp->AssociatedIrp.SystemBuffer)
        return STATUS_INVALID_PARAMETER;

    if (Acquire)
        UacpiStatus = uacpi_acquire_global_lock(0xFFFF, &Sequence);
    else
        UacpiStatus = uacpi_release_global_lock(Sequence);

    DPRINT("%s: global lock %s returned %d\n", TraceName, Acquire ? "acquire" : "release",
           (int)UacpiStatus);
    return uacpi_unlikely_error(UacpiStatus) ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
}

/* ACPI IOCTLs shared by PDOs and filters, TRUE when the IRP was completed or pended */
static
BOOLEAN
NTAPI
UacpiNtAcpiDeviceControl(
    _In_opt_ uacpi_namespace_node *Node,
    _In_z_ const char *Name,
    _In_ PDEVICE_OBJECT Self,
    _Inout_ PIRP Irp,
    _Out_ PNTSTATUS Disposition)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Code = IoStack->Parameters.DeviceIoControl.IoControlCode;
    ULONG_PTR Information = 0;
    NTSTATUS Status;

    switch (Code)
    {
        case IOCTL_ACPI_GET_DEVICE_INFORMATION:
            Status = UacpiNtGetDeviceInformation(Node, Name, Irp, &Information);
            *Disposition = UacpiNtCompleteIrp(Irp, Status, Information);
            return TRUE;

        case IOCTL_ACPI_GET_DEVICE_SPECIFIC_DATA:
            Status = UacpiNtGetDeviceSpecificData(Node, Name, Irp);
            *Disposition = UacpiNtCompleteIrp(Irp, Status, 0);
            return TRUE;

        case UACPINT_IOCTL_QUERY_BIOS_NAME:
            Status = UacpiNtQueryBiosName(Node, Name, Irp, &Information);
            *Disposition = UacpiNtCompleteIrp(Irp, Status, Information);
            return TRUE;

        case IOCTL_UACPINT_QUERY_NAMESPACE_PATH:
            Status = UacpiNtQueryNamespacePath(Node, Name, Irp, &Information);
            *Disposition = UacpiNtCompleteIrp(Irp, Status, Information);
            return TRUE;

        case UACPINT_IOCTL_REGISTER_OPREGION:
        case UACPINT_IOCTL_UNREGISTER_OPREGION:
        case UACPINT_IOCTL_TRANSLATE_BIOS_RESOURCES:
        case UACPINT_IOCTL_REGISTER_FIRMWARE_LOCK:
        case UACPINT_IOCTL_UNREGISTER_FIRMWARE_LOCK:
            DPRINT1("%s: ACPI IOCTL function %lu is not implemented\n", Name, (Code >> 2) & 0xFFF);
            *Disposition = UacpiNtCompleteIrp(Irp, STATUS_NOT_SUPPORTED, 0);
            return TRUE;

        /* Windows serves the USB4 _OSC on any ACPI device, evaluated on its own node */
        case IOCTL_UACPINT_USB4_OSC:
            *Disposition = UacpiNtUsb4DeviceControl(Node, Irp);
            return TRUE;

        case IOCTL_ACPI_ENUM_CHILDREN:
            Status = UacpiNtEnumChildren(Node, Name, Irp, &Information);
            *Disposition = UacpiNtCompleteIrp(Irp, Status, Information);
            return TRUE;

        case IOCTL_ACPI_ACQUIRE_GLOBAL_LOCK:
            Status = UacpiNtManipulateGlobalLock(TRUE, Name, Irp);
            *Disposition = UacpiNtCompleteIrp(Irp, Status, 0);
            return TRUE;

        case IOCTL_ACPI_RELEASE_GLOBAL_LOCK:
            Status = UacpiNtManipulateGlobalLock(FALSE, Name, Irp);
            *Disposition = UacpiNtCompleteIrp(Irp, Status, 0);
            return TRUE;

        /* The version 2 codes share the parser, unknown input signatures are rejected */
        case IOCTL_ACPI_EVAL_METHOD:
        case IOCTL_ACPI_EVAL_METHOD_EX:
        case IOCTL_ACPI_ASYNC_EVAL_METHOD:
        case IOCTL_ACPI_ASYNC_EVAL_METHOD_EX:
        case IOCTL_ACPI_EVAL_METHOD_V2:
        case IOCTL_ACPI_EVAL_METHOD_V2_EX:
        case IOCTL_ACPI_ASYNC_EVAL_METHOD_V2:
        case IOCTL_ACPI_ASYNC_EVAL_METHOD_V2_EX:
            if (KeGetCurrentIrql() == PASSIVE_LEVEL)
            {
                Status = UacpiNtEvaluate(Node, Name, Irp);
                *Disposition = UacpiNtCompleteIrp(Irp, Status, Irp->IoStatus.Information);
            }
            else
            {
                *Disposition = UacpiNtQueueEvaluation(Node, Name, Self, Irp);
            }
            return TRUE;

        default:
            return FALSE;
    }
}

/* APIC ID and flags of the MADT entry whose ACPI processor UID matches ProcessorId */
static
BOOLEAN
NTAPI
UacpiNtFindMadtProcessor(
    _In_ uacpi_u8 ProcessorId,
    _Out_ PULONG ApicId,
    _Out_opt_ PULONG Flags)
{
    struct acpi_madt_x2apic *X2Apic;
    struct acpi_madt_lapic *LocalApic;
    struct acpi_entry_hdr *Header;
    struct acpi_madt *Madt;
    BOOLEAN Found = FALSE;
    uacpi_table Table;
    PUCHAR Entry;
    PUCHAR End;

    if (uacpi_unlikely_error(uacpi_table_find_by_signature(ACPI_MADT_SIGNATURE, &Table)))
        return FALSE;

    if (!Table.ptr)
        return FALSE;

    Madt = Table.ptr;
    Entry = (PUCHAR)Madt->entries;
    End = (PUCHAR)Madt + Madt->hdr.length;

    while (!Found && Entry + sizeof(*Header) <= End)
    {
        Header = (struct acpi_entry_hdr *)Entry;
        if (Header->length < sizeof(*Header) || Entry + Header->length > End)
            break;

        if (Header->type == ACPI_MADT_ENTRY_TYPE_LAPIC && Header->length >= sizeof(*LocalApic))
        {
            LocalApic = (struct acpi_madt_lapic *)Entry;
            if (LocalApic->uid == ProcessorId)
            {
                *ApicId = LocalApic->id;
                if (Flags)
                    *Flags = LocalApic->flags;
                Found = TRUE;
            }
        }
        else if (Header->type == ACPI_MADT_ENTRY_TYPE_LOCAL_X2APIC &&
                 Header->length >= sizeof(*X2Apic))
        {
            X2Apic = (struct acpi_madt_x2apic *)Entry;
            if (X2Apic->uid == ProcessorId)
            {
                *ApicId = X2Apic->id;
                if (Flags)
                    *Flags = X2Apic->flags;
                Found = TRUE;
            }
        }

        Entry += Header->length;
    }

    uacpi_table_unref(&Table);
    return Found;
}

/**
 * @brief
 * Tells whether a processor object can ever run. Its MADT entry has to be
 * enabled or online capable, otherwise the processor gets no device.
 *
 * @return
 * TRUE as well when there is no MADT or the processor ID cannot be read.
 */
BOOLEAN
NTAPI
UacpiNtProcessorIsUsable(
    _In_ uacpi_namespace_node *Node)
{
    uacpi_processor_info Info;
    uacpi_table Table;
    ULONG ApicId, Flags;

    if (uacpi_unlikely_error(uacpi_table_find_by_signature(ACPI_MADT_SIGNATURE, &Table)) || !Table.ptr)
        return TRUE;
    uacpi_table_unref(&Table);

    if (!UacpiNtGetProcessorInfo(Node, &Info))
        return TRUE;

    if (!UacpiNtFindMadtProcessor(Info.id, &ApicId, &Flags))
        return FALSE;

    return (Flags & (ACPI_PIC_ENABLED | ACPI_PIC_ONLINE_CAPABLE)) != 0;
}

/* The CPU driver issues this at START to learn which processor it is */
static
BOOLEAN
NTAPI
UacpiNtProcessorObjInfo(
    _In_ PUACPINT_PDO Pdo,
    _Inout_ PIRP Irp,
    _Out_ PNTSTATUS Disposition)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    ULONG OutputLength = IoStack->Parameters.DeviceIoControl.OutputBufferLength;
    PUACPINT_PROCESSOR_OBJ_INFO Info = Irp->AssociatedIrp.SystemBuffer;
    uacpi_processor_info ProcessorInfo;
    BOOLEAN HaveInfo = FALSE;
    ULONG ShortLength;
    ULONG ApicId;

    if (IoStack->Parameters.DeviceIoControl.IoControlCode != UACPINT_IOCTL_GET_PROCESSOR_OBJ_INFO ||
        !Pdo->IsProcessor)
    {
        return FALSE;
    }

    /* acpi.sys only answers kernel mode callers */
    if (Irp->RequestorMode != KernelMode)
    {
        *Disposition = UacpiNtCompleteIrp(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
        return TRUE;
    }

    /* Everything up to the APIC ID is required */
    ShortLength = FIELD_OFFSET(UACPINT_PROCESSOR_OBJ_INFO, ApicId);
    if (OutputLength < ShortLength || !Info)
    {
        *Disposition = UacpiNtCompleteIrp(Irp, STATUS_INFO_LENGTH_MISMATCH, 0);
        return TRUE;
    }

    RtlZeroMemory(Info, (OutputLength >= sizeof(*Info)) ? sizeof(*Info) : ShortLength);

    if (Pdo->Node && UacpiNtGetProcessorInfo(Pdo->Node, &ProcessorInfo))
    {
        Info->ProcessorId = ProcessorInfo.id;
        Info->BlockAddress = ProcessorInfo.block_address;
        Info->BlockLength = ProcessorInfo.block_length;
        HaveInfo = TRUE;
    }

    if (OutputLength < sizeof(*Info))
    {
        *Disposition = UacpiNtCompleteIrp(Irp, STATUS_SUCCESS, ShortLength);
        return TRUE;
    }

    ApicId = 0xFFFFFFFF;
    if (HaveInfo)
        UacpiNtFindMadtProcessor((uacpi_u8)Info->ProcessorId, &ApicId, NULL);
    Info->ApicId = ApicId;

    *Disposition = UacpiNtCompleteIrp(Irp, STATUS_SUCCESS, sizeof(*Info));
    return TRUE;
}

NTSTATUS
NTAPI
UacpiNtPdoDeviceControl(
    _In_ PUACPINT_PDO Pdo,
    _In_ PIRP Irp)
{
    NTSTATUS Disposition;
    BOOLEAN Handled;

    if (Pdo->IsProcessor && UacpiNtProcessorObjInfo(Pdo, Irp, &Disposition))
        return Disposition;

    /* Device class IOCTLs go ahead of the evaluation path */
    if (Pdo->ButtonCaps != 0)
    {
        Disposition = UacpiNtButtonDeviceControl(Pdo, Irp, &Handled);
        if (Handled)
            return Disposition;
    }

    if (Pdo->Ec)
    {
        Disposition = UacpiNtEcDeviceControl(Pdo, Irp, &Handled);
        if (Handled)
            return Disposition;
    }

    if (Pdo->IsThermalZone)
    {
        Disposition = UacpiNtThermalDeviceControl(Pdo, Irp, &Handled);
        if (Handled)
            return Disposition;
    }

    if (UacpiNtAcpiDeviceControl(Pdo->Node, Pdo->Name, Pdo->Shared.Self, Irp, &Disposition))
        return Disposition;

    /* Bottom of the stack, nobody else can answer it */
    DPRINT("%s: IOCTL 0x%08lx is not supported\n",
           Pdo->Name,
           IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode);
    return UacpiNtCompleteIrp(Irp, STATUS_NOT_SUPPORTED, 0);
}

/* ACPI IOCTLs are served off the filter's node, the rest go down the stack */
NTSTATUS
NTAPI
UacpiNtFilterDeviceControl(
    _In_ PUACPINT_FLT Filter,
    _In_ PIRP Irp)
{
    CHAR Name[8];
    NTSTATUS Disposition;

    if (Filter->Node)
    {
        UacpiNtCopyNodeName(Filter->Node, Name);
        if (UacpiNtAcpiDeviceControl(Filter->Node, Name, Filter->Shared.Self, Irp, &Disposition))
            return Disposition;
    }

    return UacpiNtForwardAndForget(Filter->LowerDevice, Irp);
}
