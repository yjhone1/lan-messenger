# 엠관리

개인용 내부망 메신저입니다. C++17 / Qt 5·6 기반 Windows 앱입니다.

## 주요 기능

- 내부망 채팅과 여러 파일 전송
- PC 관리
- AI 에이전트 목록·검사·설정 관리
- 운영 기록과 연결 상태 점검

## v1.4.0.49

관리자 PC에서 별도 MDashboard.exe를 실행하면 설치된 메신저의 접속 목록과 그룹이 연동됩니다. 관리자 작업은 대시보드에서 시작합니다. 화면 캡처는 별도 프로그램으로 분리했습니다.

LAN Messenger 서비스는 종료될 예정입니다.
Windows 32비트·64비트 설치 파일을 제공합니다. 양쪽 PC를 같은 버전으로 업데이트하십시오.

[다운로드](https://github.com/yjhone1/m-management/releases/latest) · [관리 안내](docs/pc-management.md) · [빌드 안내](docs/build.md)

## 소스 구조

| 폴더 | 역할 |
|---|---|
| [관리자 연동](docs/pc-management.md) | 별도 실행하는 MDashboard와 메신저 연동 |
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

## 라이선스

GPL-3.0-or-later. [LICENSE](LICENSE) 참조.
