# LAN Messenger 1.4.0.29

개인용 내부망 메신저입니다. C++17 / Qt 5·6 기반 Windows 앱과 React 웹 시뮬레이터를 포함합니다.

## 주요 기능

- 내부망 채팅과 여러 파일 전송
- 화면 캡처와 PC 관리
- AI 에이전트 목록·검사·설정 관리
- 운영 기록과 연결 상태 점검

## v1.4.0.29

오프라인 PC도 관리 목록에 남아 재연결 후 오류를 확인할 수 있습니다. 대화 상대 목록 복구도 개선했습니다.

LAN Messenger 서비스는 종료될 예정입니다.
Windows 32비트·64비트 설치 파일을 제공합니다. 양쪽 PC를 같은 버전으로 업데이트하십시오.

[다운로드](https://github.com/yjhone1/lan-messenger/releases/latest) · [관리 안내](docs/pc-management.md) · [빌드 안내](docs/build.md)

## 소스 구조

| 폴더 | 역할 |
|---|---|
| `lmc/src/capture/` | 네이티브 캡처 창·정의 |
| `src/capture/` | 웹 캡처 UI·엔진·타입·테스트 |
| `lmc/src/remote/` | 원격 화면 TLS·서버·클라이언트·뷰어 |
| `lmc/src/security/` | 로컬 유틸리티 설정·프로세스 감시 |
| `lmc/src/core/`, `network/`, `messaging/` | 암호화·통신·메시징 |
| `tests/` | Qt 보안·암호화·원격 통합 테스트 및 Robot 테스트 |

## 빌드 및 테스트

Qt Core, Gui, Widgets, Network, Xml, Test와 OpenSSL 개발 패키지가 필요합니다.
Linux에는 Qt Multimedia도 필요합니다. [플랫폼별 빌드 안내](docs/build.md)도 참고하십시오.

```sh
cmake -S . -B build -G Ninja -DLMC_BUILD_TESTS=ON
cmake --build build -j4
ctest --test-dir build --output-on-failure
```

Windows 실행 파일은 `build/lmc/lmc.exe`, Linux는 `build/lmc/lan-messenger`입니다.

웹 프리뷰:

```sh
npm ci
npm run dev
npm run build
npm test
```

**웹의 암호화·원격 화면·AI 에이전트 정책은 시뮬레이션입니다.**
실제 OpenSSL 호환성이나 OS 프로세스 차단의 검증 결과를 의미하지 않습니다.
실제 암호화와 TLS 동작은 Qt 테스트로 검증합니다.

## 라이선스

GPL-3.0-or-later. [LICENSE](LICENSE) 참조.
