// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! IMFActivate is an attribute store too, where the camera service puts what HeadStart set on the
//! virtual camera. Every call goes on to a store Media Foundation made.

/// Implements IMFAttributes for `$outer`, whose field `store` is an IMFAttributes.
macro_rules! forward_attributes {
    ($outer:ty) => {
        forward_attributes!(@impl $outer,
            GetItem(guidkey: *const GUID, pvalue: *mut PROPVARIANT);
            GetString(guidkey: *const GUID, pwszvalue: PWSTR, cchbufsize: u32, pcchlength: *mut u32);
            GetAllocatedString(guidkey: *const GUID, ppwszvalue: *mut PWSTR, pcchlength: *mut u32);
            GetBlob(guidkey: *const GUID, pbuf: *mut u8, cbbufsize: u32, pcbblobsize: *mut u32);
            GetAllocatedBlob(guidkey: *const GUID, ppbuf: *mut *mut u8, pcbsize: *mut u32);
            GetUnknown(guidkey: *const GUID, riid: *const GUID, ppv: *mut *mut c_void);
            SetItem(guidkey: *const GUID, value: *const PROPVARIANT);
            DeleteItem(guidkey: *const GUID);
            DeleteAllItems();
            SetUINT32(guidkey: *const GUID, unvalue: u32);
            SetUINT64(guidkey: *const GUID, unvalue: u64);
            SetDouble(guidkey: *const GUID, fvalue: f64);
            SetGUID(guidkey: *const GUID, guidvalue: *const GUID);
            SetBlob(guidkey: *const GUID, pbuf: *const u8, cbbufsize: u32);
            LockStore();
            UnlockStore();
            GetItemByIndex(unindex: u32, pguidkey: *mut GUID, pvalue: *mut PROPVARIANT);
        );
    };
    (@impl $outer:ty, $($name:ident($($arg:ident: $ty:ty),*);)*) => {
        impl IMFAttributes_Impl for $outer {
            $(fn $name(&self, $($arg: $ty),*) -> windows_core::Result<()> {
                // SAFETY: the caller's arguments, passed on as they came.
                unsafe { (Interface::vtable(&self.store).$name)(Interface::as_raw(&self.store), $($arg),*).ok() }
            })*

            fn GetItemType(&self, guidkey: *const GUID) -> windows_core::Result<MF_ATTRIBUTE_TYPE> {
                // SAFETY: as above, here and in the rest.
                unsafe { self.store.GetItemType(guidkey) }
            }

            fn CompareItem(&self, guidkey: *const GUID, value: *const PROPVARIANT) -> windows_core::Result<BOOL> {
                unsafe { self.store.CompareItem(guidkey, value) }
            }

            fn Compare(&self, theirs: Ref<IMFAttributes>, matchtype: MF_ATTRIBUTES_MATCH_TYPE) -> windows_core::Result<BOOL> {
                unsafe { self.store.Compare(theirs.as_ref(), matchtype) }
            }

            fn GetUINT32(&self, guidkey: *const GUID) -> windows_core::Result<u32> {
                unsafe { self.store.GetUINT32(guidkey) }
            }

            fn GetUINT64(&self, guidkey: *const GUID) -> windows_core::Result<u64> {
                unsafe { self.store.GetUINT64(guidkey) }
            }

            fn GetDouble(&self, guidkey: *const GUID) -> windows_core::Result<f64> {
                unsafe { self.store.GetDouble(guidkey) }
            }

            fn GetGUID(&self, guidkey: *const GUID) -> windows_core::Result<GUID> {
                unsafe { self.store.GetGUID(guidkey) }
            }

            fn GetStringLength(&self, guidkey: *const GUID) -> windows_core::Result<u32> {
                unsafe { self.store.GetStringLength(guidkey) }
            }

            fn GetBlobSize(&self, guidkey: *const GUID) -> windows_core::Result<u32> {
                unsafe { self.store.GetBlobSize(guidkey) }
            }

            fn SetString(&self, guidkey: *const GUID, value: &PCWSTR) -> windows_core::Result<()> {
                unsafe { self.store.SetString(guidkey, *value) }
            }

            fn SetUnknown(&self, guidkey: *const GUID, unknown: Ref<IUnknown>) -> windows_core::Result<()> {
                unsafe { self.store.SetUnknown(guidkey, unknown.as_ref()) }
            }

            fn GetCount(&self) -> windows_core::Result<u32> {
                unsafe { self.store.GetCount() }
            }

            fn CopyAllItems(&self, dest: Ref<IMFAttributes>) -> windows_core::Result<()> {
                unsafe { self.store.CopyAllItems(dest.as_ref()) }
            }
        }
    };
}

pub(crate) use forward_attributes;
