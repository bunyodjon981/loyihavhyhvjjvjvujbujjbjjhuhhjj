# USB Manager Pro (Native 32-bit / x86 — Zero Dependencies)

Kompyuter uchun **hech qanday qo'shimcha kutubxona (Python, .NET, VC++ Redistributable yoki api-ms-win DLL) talab qilmaydigan** sof 32-bit (`x86`) C++ Win32 ilova.

## Moslik
- **Windows 7 SP1 (32-bit / 64-bit)**
- **Windows 8 / 8.1 / 10 / 11 (32-bit / 64-bit)**

## Asosiy imkoniyatlar
- **Hech qanday kutubxonasiz ishlaydi**: Barcha resurslar (ikonka, PNG rasm, manifest) bitta `USBManagerPro.exe` ichiga yig'ilgan va faqat Windows tizimining o'zidagi standart DLL'larga murojaat qiladi.
- **Avtomatik ishga tushish va tizim treyi**: Bir marta ochilgach Windows yuklanganda o'zi avtomatik ishga tushadi (`--tray`), `X` bosilganda orqa fonda treyda qoladi.
- **Haqiqiy USB va Telefon (MTP) aniqlash**: `WM_DEVICECHANGE` (`DBT_DEVICEARRIVAL`, `DBT_DEVICEREMOVECOMPLETE`) orqali USB fleshka, tashqi disk (`BusTypeUsb`) va MTP telefonlarni darhol aniqlaydi.
- **O'zbekcha ovozli xabar ("Dud" + TTS)**: USB ulanganda va uzilganda "dud" tovushi bilan o'zbek tilida qurilma modelini aytadi (kesh + Windows SAPI offline zaxira bilan).
- **3 soniyali o'ng-pastki bildirishnoma**: Ekranning pastki o'ng burchagida USB rasmi bilan 3 soniyali oyna chiqib yo'qoladi.
- **To'liq xotira va fayl boshqaruvi**: Jami, band va bo'sh joy (GB / MB), USB va telefon xotirasidagi barcha fayllarni ochish va kompyuterga nusxalash.

## GitHub Actions orqali tayyor `.exe` olish
1. Loyihani GitHub repository ga yuklang.
2. **Actions -> Build USB Manager Pro 32-bit EXE** avtomatik ishga tushadi.
3. **Artifacts** bo'limidan `USB-Manager-Pro-32bit-EXE` ni yuklab oling:
   - `USBManagerPro.exe` — Kutubxonasiz, to'g'ridan-to'g'ri ishlaydigan 32-bit `.exe`.
   - `USBManagerPro_Setup_x86.exe` — Windows Ilovalar bo'limiga o'rnatuvchi 32-bit Setup.
