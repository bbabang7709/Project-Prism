# 🔦 PRISM — 빛의 신전

<p align="center">
  <img src="https://img.shields.io/badge/C-17-00599C" alt="C17">
  <img src="https://img.shields.io/badge/Linux-Ubuntu%2024.04-E95420" alt="Linux, Ubuntu 24.04">
  <img src="https://img.shields.io/badge/WSL2-지원-0078D4" alt="WSL2 지원">
  <img src="https://img.shields.io/badge/외부%20라이브러리-없음-2EA44F" alt="외부 라이브러리 없음">
</p>

<p align="center">2026년 2학기 ELEC462 시스템프로그래밍 팀 프로젝트 · Team 17 · 2026.11 ~ 2026.12</p>

## 팀원 소개

<div align="center">

| [김동익](https://github.com/bbabang7709) | [이준우](https://github.com/junu0305) |
|:---:|:---:|
| <img src="https://github.com/bbabang7709.png?size=320" width="144" height="144" alt="김동익 GitHub 프로필 사진"> | <img src="https://github.com/junu0305.png?size=320" width="144" height="144" alt="이준우 GitHub 프로필 사진"> |
| **엔진 · 시스템** · 모듈 구조 설계, 렌더러·광학 엔진, 2인 협동 네트워크와 받은 값 검증 | **엔진 · 시스템** · 방 파일 실시간 다시 읽기, 성능 표시·해상도 자동 조절 |
| **게임 기능** · 시작 메뉴, 레벨 에디터, 장치와 방 설계, 되돌리기·진행 기록·힌트 | **게임 기능** · 마우스 시선(Windows 도우미), 달리기·점프, 힌트 안내자, 그래픽 개선 |
| **품질 · 도구** · 시험 도구(`make test`), 메모리 검사 빌드 | **품질 · 도구** · 오류 처리 보강, 문서 정리 |

</div>

## 게임 소개

PRISM은 터미널에서 하는 3D 광학 퍼즐 게임이에요. 거울과 프리즘을 옮기고 돌려서 빛을 꺾고, 나누고, 섞어 **모든 수정에 알맞은 색의 빛**을 보내면 문이 열려요!

GPU도 그래픽 라이브러리도 없이, 매 프레임을 **CPU 광선 추적**으로 그려 터미널 한 칸에 픽셀 2×2씩 24비트 색으로 찍어요.

혼자서 방 11개, 친구와 TCP로 연결하면 2인용 방까지 16개를 플레이할 수 있어요. 첫 방은 한 단계씩 알려 주는 튜토리얼이에요.

| 내려다보기 (방 4) | 1인칭 |
|---|---|
| ![방 4를 내려다본 화면. 프리즘이 흰빛을 빨강, 초록, 파랑으로 나누고 거울과 필터를 거쳐 수정 세 개에 닿는다](docs/images/overview.png) | ![1인칭 화면. 빨강 빛이 거울에서 꺾여 유리 블록을 지나고, 뒤로 노랑·파랑 수정과 파랑 필터가 보인다](docs/images/first-person.png) |

위 그림은 렌더러가 720×420 픽셀로 저장한 것이에요(`./prism --shot 파일.png`). 실제 터미널에서는 창의 칸 수가 해상도라서, 창을 최대화하고 글자를 작게 할수록 선명해요. [170×45칸 터미널에서 보이는 모습](docs/images/terminal.png)

## 게임 규칙

- 거울은 22.5도씩 돌아가고, 반투명 거울은 빛을 반으로 나누고, 프리즘은 흰빛을 빨강·초록·파랑으로 나눠요.
- 섞인 색 수정은 여러 빛이 함께 닿아야 켜져요(노랑 = 빨강 + 초록). 원하지 않는 색이 섞이면 켜지지 않아요.
- 발판을 밟거나 그 위에 상자를 올리면, 그리고 감지기에 빛을 보내면 창살이 열려요.
- 순간이동 고리는 빛을 벽 너머로 보내고, 빛 승강기는 빛을 높이 올려 낮은 벽을 넘겨요.
- 빛줄기 앞에 서면 몸이 빛을 가려요. 이것도 퍼즐에 쓰여요!

물체별 동작과 방 16개의 내용은 [docs/GAME.md](docs/GAME.md)에 있어요.

### 조작 키

| 동작 | 키보드·마우스 |
|---|---|
| 걷기 / 달리기 | <kbd>W</kbd> <kbd>A</kbd> <kbd>S</kbd> <kbd>D</kbd> / <kbd>Shift</kbd> + 걷기 |
| 시선 (1인칭) · 카메라 회전과 기울기 (내려다보기) | 방향키 |
| 점프 | <kbd>Space</kbd> |
| 물체 들기 · 내려놓기 | <kbd>F</kbd> 또는 왼쪽 클릭 |
| 거울 돌리기 (22.5도) | <kbd>Q</kbd> <kbd>E</kbd> 또는 마우스 휠 |
| 1인칭 ↔ 내려다보기 | <kbd>Tab</kbd> |
| 되돌리기 / 처음 상태로 | <kbd>Z</kbd> / <kbd>R</kbd> |
| 힌트 (안내자가 다음 할 일 옆으로 걸어가요) | <kbd>I</kbd> |
| 성능 표시 / 도움말 줄 / 화면 방식 | <kbd>P</kbd> / <kbd>H</kbd> / <kbd>G</kbd> |
| 메뉴로 | <kbd>Esc</kbd> |

전체 조작표는 [docs/GAME.md](docs/GAME.md#조작법-전체)에 있어요.

### 마우스 조작

마우스는 두 가지로 써요.

- **클릭과 휠은 어느 터미널에서나 동작해요.** 왼쪽 클릭으로 조준점의 물체를 들거나 내려놓고, 휠로 거울을 22.5도씩 돌려요. 터미널의 마우스 보고 기능으로 받아서 따로 설치할 것이 없어요.
- **마우스로 시선 돌리기는 Windows + WSL에서 도우미가 있을 때만 돼요.** 터미널은 포인터를 숨기거나 화면 가운데에 붙잡아 둘 수 없어요. 그래서 Windows 쪽의 작은 C 프로그램(`tools/mouselock.c`)이 포인터를 숨기고, 마우스가 움직인 양을 게임에 보내 줘요. 연결은 이 컴퓨터 안(`127.0.0.1:47017`)에서만 해요.

도우미는 한 번만 빌드하면 돼요. 이후에는 `mouselock.exe`가 게임 창까지 띄워 줘요.

```sh
sudo apt install gcc-mingw-w64-x86-64   # WSL에서 처음 한 번
make winhelper                          # tools/mouselock.exe 생성
```

Windows에서 `tools\mouselock.exe`를 더블클릭하면 `Prism` 창이 열리고 게임이 시작돼요. 게임 옵션도 그대로 넘길 수 있어요(예: `tools\mouselock.exe --join 192.168.0.10`).

- 포인터는 **1인칭으로 플레이하는 동안에만** 잡혀요. 메뉴, 에디터, 내려다보기 화면에서는 자동으로 풀려요.
- 플레이 중에 <kbd>V</kbd>로 마우스 시선을 끄고 켤 수 있어요.
- 도우미가 연결되어 있으면 키를 누르고 있는지도 도우미가 직접 읽어서, 키를 떼는 순간 정확히 멈춰요.
- 도우미가 없어도 시선은 방향키로 돌리고, 다른 기능은 모두 똑같이 써요.
- 게임이 비정상적으로 끝나 포인터가 안 보이면 `tools\mouselock.exe --restore`를 실행해요.

자세한 동작과 옵션은 [docs/WINDOWS.md](docs/WINDOWS.md)에 있어요.

### 2인 협동

![한 사람이 발판을 밟아 창살을 열고, 빛이 유리창을 지나 벽 너머 거울을 거쳐 빨강 수정에 닿는다](docs/images/coop.png)

각자 자기 터미널에서 자기 시점으로 봐요. 두 사람의 몸이 모두 빛을 가리고, 한 사람이 발판을 밟고 있어야 열리는 창살도 있어요.

방 14~16은 벽으로 나뉜 **각자의 방**에서 시작해요. 내 발판이 상대 방의 창살을 열고, 물체는 전달 창구로 건네줘야 해요. 혼자서는 절대 못 풀어요!

## 빌드와 실행

- **실행 환경** · Linux 또는 WSL2 (Ubuntu 24.04, GCC 13에서 개발)
- **터미널** · UTF-8, 24비트 색, 80×24칸 이상. Windows에서는 **Windows Terminal**을 권장해요(키 누름/뗌을 구분해요).

### Step 1. 빌드 도구 설치 (Ubuntu 기준)

```sh
sudo apt install git build-essential
```

### Step 2. 소스 코드 다운로드

```sh
git clone https://github.com/bbabang7709/Project-Prism.git
cd Project-Prism
```

### Step 3. 빌드 및 실행

```sh
make
./prism
```

시작 메뉴에서 **혼자 하기**를 고르면 아직 못 푼 첫 방(처음이면 튜토리얼)부터 시작해요. `-march=native`로 빌드하므로 실행할 컴퓨터에서 직접 빌드해 주세요.

### 둘이서 하기

1. 한 사람이 `./prism --host`로 시작하거나 메뉴에서 **호스트로 시작**을 골라요. 화면 둘째 줄에 참가할 주소가 나와요. 기본 포트는 TCP 5462예요.
2. 다른 사람은 `./prism --join 주소`로 시작하거나 메뉴의 **참가하기**에 주소를 써요. 같은 컴퓨터에서 터미널 두 개로 한다면 `127.0.0.1`이에요.

```sh
./prism --host                # 방 열기
./prism --join 192.168.0.10   # 참가 (포트를 바꿨다면 192.168.0.10:6000)
```

방 파일은 호스트에만 있으면 돼요. 참가자는 방을 네트워크로 받아요.

## 레벨 에디터

시작 메뉴의 **방 만들기**에서 기존 방을 고치거나 새 방을 만들 수 있어요. 칸을 바꿀 때마다 빛을 다시 계산해 바로 보여 줘요.

- 방향키로 커서를 옮기고, <kbd>Tab</kbd>으로 도구(벽, 유리, 거울, 수정 등)를 고른 뒤 <kbd>Enter</kbd>로 놓아요. <kbd>X</kbd>로 지우고 <kbd>Q</kbd> <kbd>E</kbd>로 돌려요.
- <kbd>V</kbd>를 누르면 별도 프로세스가 거울 각도를 모두 시험해 **풀 수 있는 방인지** 알려 줘요. 계산 중에도 에디터는 멈추지 않아요.
- <kbd>T</kbd>로 바로 시험 플레이하고, <kbd>S</kbd>로 `levels/`에 `.lvl` 텍스트 파일로 저장해요.

게임 중에 옆 창에서 방 파일을 고쳐 저장하면, 게임 안의 방이 **바로** 다시 만들어져요. 방 파일 형식은 [docs/LEVELS.md](docs/LEVELS.md)에 있어요.

## 진행 기록과 힌트

- 방을 풀고 문을 지나면 그 방과 조작 횟수가 `~/.prism_progress`에 남아요. 메뉴의 방 목록에 `✓ 7번`처럼 가장 적은 조작 횟수가 붙어요.
- 막히면 <kbd>I</kbd>를 눌러요. 지금 상태와 정답을 비교해 다음에 할 일 하나를 알려 주고, 빛나는 안내자가 그 물체 옆으로 걸어가요.
- 마지막 방을 나가면 걸린 시간과 전체 조작 횟수를 보여 줘요.

## 문제 해결

| 증상 | 해결 방법 |
|---|---|
| "80×24칸 이상이 필요해요"만 보여요 | 창을 키우거나 글자 크기를 줄여요. |
| 화면이 흐리거나 물체가 작아요 | 창을 최대화하고 글자를 작게 해요(Windows Terminal: <kbd>Ctrl</kbd> + <kbd>-</kbd>). |
| 블록 문자 사이에 줄무늬가 보여요 | <kbd>G</kbd>를 누르거나 `./prism --halfblock`으로 실행해요. |
| 키를 뗐는데 잠깐 더 걸어요 | 일반 터미널은 키를 뗀 것을 알려 주지 않아 키 반복으로 흉내 내요. Windows Terminal에서는 정확해요. |
| 계속 달리기만 해요 | Caps Lock을 꺼요. 대문자 <kbd>W</kbd> <kbd>A</kbd> <kbd>S</kbd> <kbd>D</kbd>를 <kbd>Shift</kbd> + 걷기로 읽어요. |
| 게임이 느려요 | <kbd>P</kbd>로 렌더 시간을 봐요. 느리면 해상도를 자동으로 낮춰요(85% → 70% → 55%). 창을 줄여도 빨라져요. |
| 다른 컴퓨터에서 가져온 `prism`이 실행되지 않아요 | `-march=native` 빌드라서 그 컴퓨터에서 `make`로 다시 빌드해요. |
| 참가가 안 돼요 | 호스트 화면의 주소와 포트를 확인해요. "PRISM 버전이 다릅니다"가 뜨면 두 사람 모두 같은 커밋으로 다시 빌드해요. |
| 메모장으로 고친 방이 늦게 반영돼요 | WSL의 `/mnt` 아래 파일은 변경 알림이 오지 않아 1초마다 확인해요. 잠깐 기다려 주세요. |
| 마우스로 시점이 돌아가지 않아요 | Windows용 마우스 도우미가 필요해요. [docs/WINDOWS.md](docs/WINDOWS.md)를 보고 <kbd>V</kbd>로 켜요. |

명령행 옵션 전체는 [docs/TESTING.md](docs/TESTING.md#명령행-옵션)에 있어요.

## 설계

### 이벤트 루프와 화면 출력

```mermaid
flowchart TD
    accTitle: 입력부터 터미널 출력까지
    accDescr: poll 하나가 키보드, 30fps 타이머, 방 폴더 감시, 풀이 확인 파이프, 소켓을 함께 기다려요. 타이머가 울리면 게임 틱을 돌리고, 렌더 스레드들이 그린 픽셀을 블록 문자로 바꿔 바뀐 칸만 터미널에 보내요.
    Keys["표준 입력 · 키보드와 마우스"] --> Poll["poll() 하나"]
    Timer["timerfd · 초당 30틱"] --> Poll
    Watch["inotify · levels/ 폴더"] --> Poll
    Verify["풀이 확인 자식 프로세스 · pipe"] --> Poll
    Sock["TCP 소켓 · 상대 플레이어"] --> Poll
    Poll -->|키 · 파일 · 메시지는 바로| Session["세션 · 메뉴 · 게임 · 에디터"]
    Poll -->|타이머가 울릴 때만| Tick["게임 틱 · 이동과 충돌"]
    Tick -->|물체나 몸이 움직이면| Optics["광학 · 빛줄기 선분 계산"]
    Tick --> View["View · 이번 프레임의 시점과 방"]
    Optics --> View
    View --> Render["렌더 스레드 최대 8개 · 바리어 3단계"]
    Render -->|2×2 픽셀 → 블록 문자| HUD["HUD 패널 얹기"]
    HUD -->|바뀐 칸만 write| Term["터미널 화면"]
```

게임 상태는 메인 스레드 하나만 바꿔요. 스레드는 순수 계산인 렌더링과 마우스 도우미 연결에만 써요. [이벤트 루프](src/main.c) · [세션](src/app/session.c) · [광학](src/optics/optics.c) · [렌더러](src/renderer/renderer.c) · [광선 추적](src/renderer/raycast.c) · [터미널 출력](src/platform/terminal.c)

픽셀마다 광선을 쏘아 벽은 복셀 격자(3D DDA)로, 사람은 원기둥·구 방정식으로, 물체는 거리 함수(SDF)를 따라가 처음 닿는 점을 찾고, 그 점의 재질 색에 받은 빛을 곱해 색을 정해요. 자세한 내용은 [docs/DESIGN.md](docs/DESIGN.md)에 있어요.

### 2인 협동 통신

호스트가 규칙을 모두 처리하고, 참가자는 키와 조작을 보내고 결과를 받아 그려요. 빛줄기는 보내지 않아요. 참가자가 받은 물체 상태로 같은 광학 계산을 다시 해요. [네트워크](src/net/net.c)

```mermaid
sequenceDiagram
    accTitle: 2인 협동 접속부터 플레이 중 상태 전달까지
    accDescr: 참가자가 HELLO로 버전을 확인하면 호스트가 자리와 방을 보내요. 플레이 중에는 매 틱 참가자가 키를, 호스트가 상태를 보내요.
    participant H as 호스트
    participant J as 참가자
    J->>H: HELLO · 매직 값과 프로토콜 버전 9
    H->>J: WELCOME · 2번 자리
    H->>J: LEVEL · 방 전체
    loop 매 틱 (초당 30번)
        J->>H: INPUT · 누른 키와 시선
        H->>J: STATE · 두 사람, 물체, 알림
    end
    J->>H: ACTION · 들기, 돌리기, 되돌리기, 힌트 (누를 때만)
    Note over H,J: 받은 값은 범위와 NaN을 검사한 뒤에만 써요
```

### 사용한 시스템 프로그래밍 요소

| 부분 | 시스템 프로그래밍 요소 | 코드 |
|---|---|---|
| 렌더러 | 작업 스레드(`pthread_create`), 바리어 3단계(`pthread_barrier_wait`), 뮤텍스·조건 변수로 만든 시작 관문, `sysconf`로 코어 수 | `src/renderer/` |
| 터미널 출력 | `tcgetattr`/`tcsetattr` raw 모드, `ioctl(TIOCGWINSZ)`, 부분 쓰기와 `EINTR`를 처리하는 `write`, `sigaction`으로 종료 시 복구 | `src/platform/terminal.c` |
| 이벤트 루프 | `poll` 하나로 표준 입력, `timerfd`(30fps), inotify, 풀이 확인 파이프, 소켓을 함께 기다림 | `src/main.c` |
| 2인 협동 | 논블로킹 TCP(`socket`, `accept4`, `connect`, `fcntl`), 5초 제한 접속(`SO_ERROR`), 바이너리 프로토콜(버전 9), 받은 값의 범위·NaN 검사 | `src/net/` |
| 방 파일 | `open`/`fstat`/`read`, `inotify`로 실시간 다시 읽기, 임시 파일 → `fsync` → `rename` 원자적 저장 | `src/world/` |
| 마우스 도우미 | 127.0.0.1 TCP 서버 스레드, 뮤텍스로 이동량 나눠 쓰기 | `src/platform/bridge.c` |
| 프로세스 | 에디터의 풀이 확인을 `fork`한 자식이 계산하고 `pipe2`로 결과를 보냄. 30초 제한과 ESC 취소는 `kill`, 모든 경우에 `waitpid`로 회수, `prctl`로 부모가 죽으면 함께 종료 | `src/game/verify.c`, `src/game/editor.c` |
| 시험 | `fork`, `execv`, `dup2`, `waitpid`로 기준 커밋 빌드와 결과 비교 | `tests/baseline.c` |

서로 다른 시스템 콜 43개를 써요. 전체 목록과 쓰는 곳은 [docs/DESIGN.md](docs/DESIGN.md#사용한-시스템-콜-전체)에 있어요.

### 프로젝트 구조와 코드 규모

| 폴더 | 하는 일 | 코드 줄 수 |
|---|---|---:|
| `src/game/` | 게임 규칙, 풀이·힌트, 튜토리얼, HUD·메뉴·에디터 화면 | 2,633 |
| `src/renderer/` | 광선 추적, 물체 SDF, 렌더 스레드, PNG 저장 | 1,228 |
| `src/main.c`, `src/app/` | 시작 순서, 30fps 이벤트 루프, 명령행 옵션, 시험 모드, 세션 | 757 |
| `src/world/` | 방 파일 읽기·검사·저장, 블록과 물체(`World`), 폴더 감시 | 757 |
| `src/net/` | 2인 협동 TCP | 547 |
| `src/platform/` | 터미널, 입력, 마우스 도우미 연결 | 524 |
| `src/optics/` | 빛 시뮬레이션 | 377 |
| `src/common/` | 공통 상수와 타입 | 28 |
| **합계** | | **6,851** |

`src/`의 `.c`·`.h`에서 주석과 빈 줄을 뺀 줄 수예요. 그 밖에 `levels/`(방 파일 16개), `docs/`(문서), `tests/`(시험 프로그램, 366줄), `tools/`(Windows 마우스 도우미, 439줄)가 있어요. 파일 하나하나의 설명은 [docs/DESIGN.md](docs/DESIGN.md#파일-구조)에 있어요.

## 테스트와 기여

| 명령 | 확인할 내용 |
|---|---|
| `make test` | 기준 커밋(기본: 마지막 커밋)을 따로 빌드해 같은 옵션으로 실행하고 상태 출력과 스크린샷을 비교해요. 모든 방이 풀리는지도 확인해요. |
| `make check` | 모든 방이 닫힌 문으로 시작하고 풀 수 있는지만 확인해요. |
| `make sanitize` | AddressSanitizer·UBSan 빌드(`prism-san`)로 메모리 오류를 찾아요. |
| `make style` | 한 줄 120칸, 탭, 줄 끝 공백 등 [코드 규칙](docs/STYLE.md)을 확인해요. |

작업 브랜치는 `main`에서 `feature/…`, `fix/…`, `refactor/…`처럼 만들어 머지해요. 커밋 제목은 무엇을 바꿨는지 한 문장으로 써요. 커밋하기 전에 `make`, `make test`, `make style`이 통과하는지 확인해요. 시험 방법과 메모리 검사 결과는 [docs/TESTING.md](docs/TESTING.md)에 있어요.

## 문서

| 문서 | 내용 |
|---|---|
| [docs/DESIGN.md](docs/DESIGN.md) | 엔진 설계와 구현, 모듈 의존 관계, 시스템 콜 전체, 파일 구조 |
| [docs/GAME.md](docs/GAME.md) | 물체와 규칙, 방 16개, 메뉴와 조작법 전체 |
| [docs/LEVELS.md](docs/LEVELS.md) | 레벨 에디터, 방 파일 형식 |
| [docs/TESTING.md](docs/TESTING.md) | 시험, 메모리 검사, 명령행 옵션 |
| [docs/STYLE.md](docs/STYLE.md) | 코드 작성 규칙 |
| [docs/WINDOWS.md](docs/WINDOWS.md) | (선택) Windows 마우스 시선 도우미 |
