# Wireless Device Battery Monitor

يعرض نسبة بطارية أجهزتك اللاسلكية في شريط مهام ويندوز.
خفيف، بسيط، ومفتوح المصدر.

## التشغيل
شغّل `WirelessBatteryMonitor.exe` مباشرة — بدون تثبيت وبدون أي مكتبات إضافية.
- أيقونة بجانب الساعة تعرض أقل نسبة بطارية برقم وشريط ملوّن.
- اضغط الأيقونة لفتح قائمة كل الأجهزة ونسبها.
- زر أيمن على الأيقونة: تحديث، تشغيل مع ويندوز، تنبيه انخفاض البطارية، تقرير تشخيص، خروج.
- إغلاق النافذة يخفيها لشريط المهام ولا يغلق التطبيق.
- تنبيه تلقائي عند وصول أي جهاز متصل إلى 20% أو أقل (مرة واحدة حتى يُشحن).

## الخفة
- ملف واحد ~70KB، ويندوز أصلي (Win32) بدون .NET أو Electron.
- يفحص كل 30 ثانية فقط، فاستهلاك المعالج شبه صفر والذاكرة بضعة ميغابايت.

## من أين يقرأ النسبة؟
1. خاصية بطارية البلوتوث في ويندوز (نفس ما تعرضه الإعدادات) — سماعات HFP وغيرها.
2. خدمة بطارية BLE القياسية (GATT 0x180F) — أجهزة بلوتوث LE.
3. XInput — يد تحكم Xbox (النسبة تقريبية لأن ويندوز يعطي مستويات فقط).

## حدود صريحة
- إذا النسبة ما تظهر في إعدادات ويندوز > بلوتوث والأجهزة، فالجهاز ما يعرضها لويندوز أصلًا ولن تظهر هنا.
- بعض أجهزة الدونجل الخاص (Logitech / Razer وغيرها) لا تعرض بطاريتها لويندوز، فتحتاج برنامج الشركة.
- الجهاز غير المتصل يظهر بآخر نسبة معروفة مع تنبيه أنه غير متصل.

## البناء من المصدر
على ويندوز مع MinGW-w64: شغّل `build.bat`
أو على لينكس: `x86_64-w64-mingw32-windres src/app.rc -O coff -o src/app.res`
ثم `x86_64-w64-mingw32-gcc -O2 -s -mwindows -municode src/main.c src/app.res -o WirelessBatteryMonitor.exe -lsetupapi -lshell32 -lgdi32 -luser32 -ladvapi32 -static-libgcc`

## اللغة / Language
الواجهة عربية أو إنجليزية تلقائيًا حسب لغة ويندوز، وتقدر تبدّلها من قائمة زر أيمن على أيقونة شريط المهام.
The UI follows your Windows language (Arabic or English) and can be switched from the tray icon's right-click menu.

## Disclosure & Disclaimer

WATTLY was built entirely with artificial intelligence.

Provided as-is without warranty of any kind. Use at your own risk; the
developer accepts no liability for any damage, data loss, or device issues
arising from its use, including writing settings to device memory.

WATTLY is not affiliated with or endorsed by Razer, Logitech, Microsoft, or
any other company. All trademarks belong to their owners.

License: MIT. Local data only, no account, no tracking.

## Updates

WATTLY checks GitHub Releases for a newer version at startup and from
Settings. Set your repository in `WATTLY_REPO` in `src/main.c`, publish a
release tagged `vX.Y.Z` with `WATTLY.exe` attached, and users will be
notified in-app.

## كيف تحمّله وتشغّله (للمبتدئين)

1. من صفحة الإصدارات حمّل ملف `WATTLY.exe`.
2. اضغط الملف مرتين. إذا طلع تحذير ويندوز اضغط **More info** ثم **Run anyway**.
3. وصّل ماوسك أو سماعتك، وبيظهر في البرنامج مع بطاريته.
4. ما يحتاج تثبيت ولا حساب. التحديثات توصلك داخل البرنامج.
