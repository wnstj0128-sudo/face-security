# Bundled fonts

Unmodified official JetBrains Mono v2.304 and Pretendard v1.3.9, Regular/Medium/SemiBold.
Both are SIL OFL 1.1. Copyright and complete license notices are in JetBrainsMono-OFL.txt and Pretendard-LICENSE.txt. Keep these files when copying this folder.
Pinned source URLs and SHA-256 hashes are in manifest.json. Fonts are loaded locally with QFontDatabase; no system installation or runtime download occurs.

Theme roles: technical Latin/digits use JetBrains Mono; Korean body text uses Pretendard. Fallbacks: Consolas/Cascadia Mono; Noto Sans KR/Malgun Gothic/Segoe UI. Missing fonts do not prevent startup.
FACESECURITY_NO_BUNDLED_FONTS=1 is a developer-only fallback test switch; normal operation loads this folder next to the EXE.
