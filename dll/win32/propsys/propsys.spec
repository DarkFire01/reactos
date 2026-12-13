  3 stub GetProxyDllInfo
  4 stdcall -version=0x601+ SHGetPropertyStoreForWindow(ptr ptr ptr)

400 stub PROPSYS_400
402 stub PROPSYS_402
403 stub PROPSYS_403
404 stub PROPSYS_404
405 stub PROPSYS_405
406 stub PROPSYS_406
407 stub PROPSYS_407
408 stdcall -noname PSCreatePropertyKeyStore(ptr long ptr ptr)
409 stub PROPSYS_409
410 stub PROPSYS_410
411 stub PROPSYS_411
412 stub PROPSYS_412
413 stub PROPSYS_413
414 stub PROPSYS_414
415 stub PROPSYS_415
416 stub PROPSYS_416
417 stub PROPSYS_417
418 stub PROPSYS_418
420 stub PROPSYS_420
421 stub PROPSYS_421
422 stub PROPSYS_422

@ stub ClearPropVariantArray
@ stub ClearVariantArray
@ stdcall -private DllCanUnloadNow()
@ stdcall -private DllGetClassObject(ptr ptr ptr)
@ stdcall -private DllRegisterServer()
@ stdcall -private DllUnregisterServer()
@ stub InitPropVariantFromBooleanVector
@ stdcall InitPropVariantFromBuffer(ptr long ptr)
@ stdcall InitPropVariantFromCLSID(ptr ptr)
@ stdcall InitPropVariantFromDoubleVector(ptr long ptr)
@ stub InitPropVariantFromFileTime
@ stub InitPropVariantFromFileTimeVector
@ stdcall InitPropVariantFromGUIDAsString(ptr ptr)
@ stub InitPropVariantFromInt16Vector
@ stub InitPropVariantFromInt32Vector
@ stub InitPropVariantFromInt64Vector
@ stdcall InitPropVariantFromPropVariantVectorElem(ptr long ptr)
@ stub InitPropVariantFromResource
@ stub InitPropVariantFromStrRet
@ stub InitPropVariantFromStringAsVector
@ stdcall InitPropVariantFromStringVector(ptr long ptr)
@ stub InitPropVariantFromUInt16Vector
@ stub InitPropVariantFromUInt32Vector
@ stub InitPropVariantFromUInt64Vector
@ stub InitPropVariantVectorFromPropVariant
@ stub InitVariantFromBooleanArray
@ stdcall InitVariantFromBuffer(ptr long ptr)
@ stub InitVariantFromDoubleArray
@ stdcall InitVariantFromFileTime(ptr ptr)
@ stub InitVariantFromFileTimeArray
@ stdcall InitVariantFromGUIDAsString(ptr ptr)
@ stub InitVariantFromInt16Array
@ stub InitVariantFromInt32Array
@ stub InitVariantFromInt64Array
@ stdcall InitVariantFromResource(ptr long ptr)
@ stub InitVariantFromStrRet
@ stub InitVariantFromStringArray
@ stub InitVariantFromUInt16Array
@ stub InitVariantFromUInt32Array
@ stub InitVariantFromUInt64Array
@ stub InitVariantFromVariantArrayElem
@ stdcall PSCoerceToCanonicalValue(ptr ptr)
@ stub PSCreateAdapterFromPropertyStore
@ stdcall PSCreateDelayedMultiplexPropertyStore(long ptr ptr long ptr ptr)
@ stdcall PSCreateMemoryPropertyStore(ptr ptr)
@ stdcall PSCreateMultiplexPropertyStore(ptr long ptr ptr)
@ stub PSCreatePropertyChangeArray
@ stdcall PSCreatePropertyStoreFromObject(ptr long ptr ptr)
@ stub PSCreatePropertyStoreFromPropertySetStorage
@ stub PSCreateSimplePropertyChange
@ stdcall PSEnumeratePropertyDescriptions(long ptr ptr)
@ stdcall PSFormatForDisplay(ptr ptr long ptr long)
@ stdcall PSFormatForDisplayAlloc(ptr ptr long ptr)
@ stdcall PSFormatPropertyValue(ptr ptr long ptr)
@ stub PSGetItemPropertyHandler
@ stub PSGetItemPropertyHandlerWithCreateObject
@ stdcall PSGetNameFromPropertyKey(ptr ptr)
@ stub PSGetNamedPropertyFromPropertyStorage
@ stdcall PSGetPropertyDescription(ptr ptr ptr)
@ stdcall PSGetPropertyDescriptionByName(wstr ptr ptr)
@ stdcall PSGetPropertyDescriptionListFromString(wstr ptr ptr)
@ stub PSGetPropertyFromPropertyStorage
@ stdcall PSGetPropertyKeyFromName(wstr ptr)
@ stdcall PSGetPropertySystem(ptr ptr)
@ stdcall PSGetPropertyValue(ptr ptr ptr)
@ stub PSLookupPropertyHandlerCLSID
@ stdcall PSPropertyBag_Delete(ptr wstr)
@ stdcall PSPropertyBag_ReadBOOL(ptr wstr ptr)
@ stdcall PSPropertyBag_ReadBSTR(ptr wstr ptr)
@ stdcall PSPropertyBag_ReadDWORD(ptr wstr ptr)
@ stdcall PSPropertyBag_ReadGUID(ptr wstr ptr)
@ stdcall PSPropertyBag_ReadInt(ptr wstr ptr)
@ stdcall PSPropertyBag_ReadLONG(ptr wstr ptr) PSPropertyBag_ReadInt
@ stdcall PSPropertyBag_ReadPOINTL(ptr wstr ptr)
@ stdcall PSPropertyBag_ReadPOINTS(ptr wstr ptr)
@ stdcall PSPropertyBag_ReadPropertyKey(ptr wstr ptr)
@ stdcall PSPropertyBag_ReadRECTL(ptr wstr ptr)
@ stdcall PSPropertyBag_ReadSHORT(ptr wstr ptr)
@ stdcall PSPropertyBag_ReadStr(ptr wstr ptr long)
@ stdcall PSPropertyBag_ReadStrAlloc(ptr wstr ptr)
@ stdcall PSPropertyBag_ReadStream(ptr wstr ptr)
@ stdcall PSPropertyBag_ReadType(ptr wstr ptr long)
@ stdcall PSPropertyBag_ReadULONGLONG(ptr wstr ptr)
@ stdcall PSPropertyBag_ReadUnknown(ptr wstr ptr ptr)
@ stdcall PSPropertyBag_WriteBOOL(ptr wstr long)
@ stdcall PSPropertyBag_WriteBSTR(ptr wstr wstr)
@ stdcall PSPropertyBag_WriteDWORD(ptr wstr long)
@ stdcall PSPropertyBag_WriteGUID(ptr wstr ptr)
@ stdcall PSPropertyBag_WriteInt(ptr wstr long)
@ stdcall PSPropertyBag_WriteLONG(ptr wstr long) PSPropertyBag_WriteInt
@ stdcall PSPropertyBag_WritePOINTL(ptr wstr ptr)
@ stdcall PSPropertyBag_WritePOINTS(ptr wstr ptr)
@ stdcall PSPropertyBag_WritePropertyKey(ptr wstr ptr)
@ stdcall PSPropertyBag_WriteRECTL(ptr wstr ptr)
@ stdcall PSPropertyBag_WriteSHORT(ptr wstr long)
@ stdcall PSPropertyBag_WriteStr(ptr wstr wstr)
@ stdcall PSPropertyBag_WriteStream(ptr wstr ptr) PSPropertyBag_WriteUnknown
@ stdcall PSPropertyBag_WriteULONGLONG(ptr wstr int64)
@ stdcall PSPropertyBag_WriteUnknown(ptr wstr ptr)
@ stdcall PSPropertyKeyFromString(wstr ptr)
@ stdcall PSRefreshPropertySchema()
@ stdcall PSRegisterPropertySchema(wstr)
@ stdcall PSSetPropertyValue(ptr ptr ptr)
@ stdcall PSStringFromPropertyKey(ptr ptr long)
@ stdcall PSUnregisterPropertySchema(wstr)
@ stdcall PropVariantChangeType(ptr ptr long long)
@ stdcall PropVariantCompareEx(ptr ptr long long)
@ stub PropVariantGetBooleanElem
@ stub PropVariantGetDoubleElem
@ stdcall PropVariantGetElementCount(ptr)
@ stub PropVariantGetFileTimeElem
@ stub PropVariantGetInt16Elem
@ stub PropVariantGetInt32Elem
@ stub PropVariantGetInt64Elem
@ stdcall PropVariantGetStringElem(ptr long ptr)
@ stub PropVariantGetUInt16Elem
@ stub PropVariantGetUInt32Elem
@ stub PropVariantGetUInt64Elem
@ stdcall PropVariantToBSTR(ptr ptr)
@ stdcall PropVariantToBoolean(ptr ptr)
@ stub PropVariantToBooleanVector
@ stub PropVariantToBooleanVectorAlloc
@ stdcall PropVariantToBooleanWithDefault(ptr long)
@ stdcall PropVariantToBuffer(ptr ptr long)
@ stdcall PropVariantToDouble(ptr ptr)
@ stub PropVariantToDoubleVector
@ stub PropVariantToDoubleVectorAlloc
@ stub PropVariantToDoubleWithDefault
@ stub PropVariantToFileTime
@ stub PropVariantToFileTimeVector
@ stub PropVariantToFileTimeVectorAlloc
@ stdcall PropVariantToGUID(ptr ptr)
@ stdcall PropVariantToInt16(ptr ptr)
@ stub PropVariantToInt16Vector
@ stub PropVariantToInt16VectorAlloc
@ stub PropVariantToInt16WithDefault
@ stdcall PropVariantToInt32(ptr ptr)
@ stub PropVariantToInt32Vector
@ stub PropVariantToInt32VectorAlloc
@ stdcall PropVariantToInt32WithDefault(ptr long)
@ stdcall PropVariantToInt64(ptr ptr)
@ stub PropVariantToInt64Vector
@ stub PropVariantToInt64VectorAlloc
@ stub PropVariantToInt64WithDefault
@ stub PropVariantToStrRet
@ stdcall PropVariantToString(ptr ptr long)
@ stdcall PropVariantToStringAlloc(ptr ptr)
@ stub PropVariantToStringVector
@ stub PropVariantToStringVectorAlloc
@ stdcall PropVariantToStringWithDefault(ptr wstr)
@ stdcall PropVariantToUInt16(ptr ptr)
@ stub PropVariantToUInt16Vector
@ stub PropVariantToUInt16VectorAlloc
@ stub PropVariantToUInt16WithDefault
@ stdcall PropVariantToUInt32(ptr ptr)
@ stdcall PropVariantToUInt32Vector(ptr ptr long ptr)
@ stub PropVariantToUInt32VectorAlloc
@ stdcall PropVariantToUInt32WithDefault(ptr long)
@ stdcall PropVariantToUInt64(ptr ptr)
@ stub PropVariantToUInt64Vector
@ stub PropVariantToUInt64VectorAlloc
@ stub PropVariantToUInt64WithDefault
@ stdcall PropVariantToVariant(ptr ptr)
@ stub StgDeserializePropVariant
@ stub StgSerializePropVariant
@ stdcall VariantCompare(ptr ptr)
@ stub VariantGetBooleanElem
@ stub VariantGetDoubleElem
@ stub VariantGetElementCount
@ stub VariantGetInt16Elem
@ stub VariantGetInt32Elem
@ stub VariantGetInt64Elem
@ stub VariantGetStringElem
@ stub VariantGetUInt16Elem
@ stub VariantGetUInt32Elem
@ stub VariantGetUInt64Elem
@ stdcall VariantToBoolean(ptr ptr)
@ stub VariantToBooleanArray
@ stub VariantToBooleanArrayAlloc
@ stdcall VariantToBooleanWithDefault(ptr long)
@ stdcall VariantToBuffer(ptr ptr long)
@ stub VariantToDosDateTime
@ stub VariantToDouble
@ stub VariantToDoubleArray
@ stub VariantToDoubleArrayAlloc
@ stub VariantToDoubleWithDefault
@ stub VariantToFileTime
@ stdcall VariantToGUID(ptr ptr)
@ stub VariantToInt16
@ stub VariantToInt16Array
@ stub VariantToInt16ArrayAlloc
@ stub VariantToInt16WithDefault
@ stdcall VariantToInt32(ptr ptr)
@ stub VariantToInt32Array
@ stub VariantToInt32ArrayAlloc
@ stdcall VariantToInt32WithDefault(ptr long)
@ stub VariantToInt64
@ stub VariantToInt64Array
@ stub VariantToInt64ArrayAlloc
@ stub VariantToInt64WithDefault
@ stdcall VariantToPropVariant(ptr ptr)
@ stub VariantToStrRet
@ stdcall VariantToString(ptr ptr long)
@ stub VariantToStringAlloc
@ stub VariantToStringArray
@ stub VariantToStringArrayAlloc
@ stdcall VariantToStringWithDefault(ptr wstr)
@ stub VariantToUInt16
@ stub VariantToUInt16Array
@ stub VariantToUInt16ArrayAlloc
@ stub VariantToUInt16WithDefault
@ stdcall VariantToUInt32(ptr ptr)
@ stub VariantToUInt32Array
@ stub VariantToUInt32ArrayAlloc
@ stdcall VariantToUInt32WithDefault(ptr long)
@ stub VariantToUInt64
@ stub VariantToUInt64Array
@ stub VariantToUInt64ArrayAlloc
@ stub VariantToUInt64WithDefault
