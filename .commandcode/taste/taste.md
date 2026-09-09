# Taste

- Communicates in Simplified Chinese when asking questions about this project (every question and instruction in this session was in Chinese). Confidence: 0.9
- Wants debugging/analysis conclusions written up as a markdown fix-plan document in the project (e.g., "列成修复计划md"), rather than left only in chat. Confidence: 0.9
- Treats a fix-plan markdown in docs/ as an executable task spec: after it is written, instructs the assistant to carry it out ("执行 docs/…修复计划.md" / "详细列入修复计划中然后执行") and expects the document to be updated with execution status/completion marks as steps are done. Confidence: 0.9
- After krkrsdl3 android-arm64 changes build successfully, deploys the produced .so by copying it over the one in the TyranorNext Android engine project (engine/src/main/jniLibs/arm64-v8a/libkrkrsdl3.so) so device testing happens via TyranorNext. Confidence: 0.8
- Runs the on-device verification himself and reports results by pasting the full raw, unfiltered logcat dump into chat — sometimes with a screenshot and a terse verdict (e.g., "还是黑屏"), sometimes with no verdict text at all — expecting the assistant to locate and interpret the relevant diagnostic lines itself rather than asking follow-up questions. Confidence: 0.9
