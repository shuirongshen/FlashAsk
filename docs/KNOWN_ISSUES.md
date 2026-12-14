# Known Issues & Current Limitations

1. **LaTeX Math Typography Fallback**:
   - Inline (`$...$`, `\(...\)`) and block (`$$...$$`, `\[...\]`) math expressions are formatted natively into Unicode mathematical typography (Greek letters, operators, relations, superscripts/subscripts, `\frac`, `\sqrt`, `\mathbb`, etc.) rendered via DirectWrite (`Cambria Math`).
   - Full 2D TeX typesetting (stacked multi-level fractions, multi-row `\begin{matrix}` / `\begin{aligned}` environments, large stretched integrals/brackets) is **not** yet implemented in v1.0 and falls back to clean simplified text layout to avoid bundling a browser engine or TeX runtime.
2. **Text Selection Inside Chat Viewport**:
   - The Direct2D chat viewport supports one-click copying of entire AI replies (`复制`) and individual fenced code blocks (`复制代码`), as well as clicking citations and links. Free-form mouse-drag character-range selection across arbitrary Markdown paragraphs is planned for a future update.
3. **Windows Desktop Runtime Verification Pending**:
   - Release artifacts in this build were cross-compiled on Debian Linux via MinGW-w64. Live Windows 10/11 desktop checks (global hotkey wake latency P50/P95, Private Working Set after 100x show/hide, multi-monitor DPI scaling, and live Chinese IME composition) must be executed on a Windows host using `test.ps1`.
4. **Screen Capture Mode**:
   - By design, waking FlashAsk from hidden (`Alt + Space`) automatically captures the **full active monitor** before showing the window when `附带截屏` is enabled (default ON), with no region-selection overlay or extra shortcut.
