# Project Agent Rules (`archflip`)

## Objective
Port native Arch Linux ARM to an Unlocked/Rooted Samsung Galaxy Z Flip 3 (`samsung-b2q`, Qualcomm SM8350), physically separating console sessions by hinge state:
- **Unfold:** Main panel → `tty1`
- **Fold:** Cover panel → `tty2`

## Hard Constraints
- **No Unapproved Device Execution:** NEVER auto-run `adb shell su`, `heimdall flash`, `dd`, or any live-device access/flashing commands. Always write device-execution scripts to files and wait for the user's manual approval and execution output.
- **Zero-Hallucination on Hardware:** NEVER guess or fabricate unverified hardware values (DTS regulator phandles, clocks, GPIOs, MIPI DSI init sequences, etc.).
- **No Destructive Partition Touch:** NEVER write to `efs`, `persist`, `modem`, `param`, or `xbl` partitions.

## Codex Worker Delegation (GPT-6.2 Astra)

In this project, use **GPT-6.2 Astra** (`gpt-6.2-astra`) in Codex via `codex exec` as a one-round worker for dense code/patch generation (DTS, `drm_panel`, `evdev` hinge-switching daemon, etc.).

### Invocation Notes
- Run `codex exec` outside the sandbox (`BypassSandbox: true`), as `codex` is not available on the default sandboxed `PATH` and requires network access.
- Model flag: `-m gpt-6.2-astra` (also configured as the default in `~/.codex/config.toml`).
- Use `--ephemeral` for one-round stateless worker calls.
- Use `-s read-only` for inspection/review tasks and `-s workspace-write` (with `--approve-for-me` or `-c approval_policy="never"` as needed) for editing/build tasks.
- Include `--skip-git-repo-check` if the directory is not a Git repository.

### Mandatory One-Round Task Packet Format
Always inject Ground-Truth Context extracted directly from local kernel trees and device dumps so the worker never guesses kernel APIs or hardware specs:

```text
[TASK PACKET: <작업명>]
1. Goal & Scope:
   - 대상 파일 경로 및 정확한 구현 범위 (1회 호출로 완료 가능한 단일 모듈/패치 단위)
2. Ground-Truth Context (플래너가 로컬에서 직접 발췌해 주입):
   - Target Kernel Version & Headers: (예: include/drm/drm_panel.h, sm8350.dtsi 관련 발췌)
   - Reference Implementation: (유사한 기존 메인라인 드라이버/DTS 노드 1개)
   - Device Dump Evidence: (추출한 /proc/device-tree, dmesg, MIPI init sequence 등 원문)
3. Strict Rules for Worker:
   - 제공된 Ground-Truth Context에 없는 regulator, clock, GPIO, register 값, 커널 API는 절대 임의로 생성하거나 우회하지 말 것.
   - 정보 부족으로 컴파일/동작을 보장할 수 없으면 패치를 억지로 완성하지 말고 중단할 것.
4. Required Output Schema:
   - `status`: "READY_FOR_BUILD" | "BLOCKED_MISSING_INFO"
   - `diff`: unified diff 형식의 패치 (BLOCKED 시 빈 값)
   - `missing_hardware_info`: 누락된 덤프/레지스터/핀맵 항목 리스트 (없으면 빈 배열)
   - `unverified_assumptions`: Ground-Truth에서 직접 확인되지 않은 가정 사항 (반드시 빈 배열이어야 통과)
   - `verification_cmd`: 플래너가 로컬에서 실행할 정적/빌드 검증 명령 (예: make ARCH=arm64 dtbs)
```
