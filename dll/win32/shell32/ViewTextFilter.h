#pragma once

/* Text filter the frame looks for to treat the view as a searchable folder */
static const IID SHELL32_IID_IViewTextFilter =
    {0xa5da0c32, 0x4f6c, 0x4aaa, {0xa6, 0xbc, 0xa7, 0xc1, 0xfe, 0x27, 0xa0, 0x59}};

struct DECLSPEC_NOVTABLE IViewTextFilter : public IUnknown
{
    STDMETHOD(FilterByCondition)(_In_opt_ IUnknown *punkCondition) = 0;
    STDMETHOD(FilterByText)(_In_ PCWSTR pszText, _In_ PCWSTR pszStrippedText) = 0;
    STDMETHOD(StackByProperty)(_In_ REFPROPERTYKEY key) = 0;
    STDMETHOD(FilterContent)() = 0;
};
