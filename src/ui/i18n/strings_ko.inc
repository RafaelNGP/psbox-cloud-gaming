// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 RafaelNGP
constexpr Column kKorean = {
    "PSBox 클라우드 게이밍",                             // AppName
    "PSBOX 클라우드 게이밍",                             // CloudGaming
    "로그인 중...",                                  // SigningIn
    "로그인 코드를 받는 중...",                      // RequestingCode
    "게임 로드 중...",                          // LoadingGames
    "플레이하려면 로그인하세요",                                // SignInTitle
    "휴대폰이나 컴퓨터에서 다음으로 이동하세요.",               // SignInStep1
    "그리고 이 코드를 입력하세요",                            // SignInStep2
    "스캔하여 페이지를 연 다음 코드를 입력하세요.",     // SignInScan
    "로그인을 기다리는 중...",                  // SignInWaiting
    "다시 뛰어들어",                                   // JumpBackIn
    "플레이",                                           // Play
    "뒤로",                                           // Back
    "선택",                                         // Select
    "로그아웃",                                       // SignOut
    "취소",                                         // Cancel
    "다시 시도하세요",                                      // TryAgain
    "게임 준비하기",                        // GettingReady
    "당신은 대기열에 있습니다. 예상 대기 시간: %s",        // InQueue
    "연결 중...",                                  // Connecting
    "스트림을 시작하는 중...",                         // StartingStream
    "터치패드: ↓ 이 메뉴 · ↑ Xbox 버튼",            // MenuGestureHint
    "스트림 종료됨",                                   // StreamEnded
    "문제가 발생했습니다.",                           // ErrorTitle
    "%s로 로그인됨",                                // SignedInAs
    "아직 표시할 게임이 없습니다.",                           // NoGames
    "작성자: %s",                                          // PublisherBy
    "설정",                                       // Settings
    "언어",                                       // Language
    "스트림 해상도",                              // Resolution
    "서버 지역",                                  // Region
    "자동(%s)",                                 // RegionAuto
    "1080p(풀 HD)",                                // Res1080
    "720p(데이터 사용량이 적음)",                          // Res720
    "최고(자동)",                                    // ResBest
    "1080p(8Mbps)",                                 // Res1080_8M
    "최대 1080p(본사)",                                 // Res1080HQ
    "해상도와 지역은 시작하는 다음 게임에 적용됩니다.",  // SettingsNote
    "변경",                                         // Change
    "조정하다",                                         // Adjust
    "로그아웃하려면 길게 누르세요.",                               // HoldSignOut
    "로그아웃하려면 계속 기다리세요(%s)",                  // SigningOutIn
    "로그인 실패: %s",                             // SignInFailed
    "브라우저에서 로그인이 완료되지 않았습니다. 개인 Microsoft 계정을 사용하여 모든 보안 프롬프트/2FA를 완료하고 앱에 대한 액세스 권한을 부여하세요.",  // SignInInteractionRequired
    "게임 목록을 로드할 수 없습니다: %s",               // LibraryFailed
    "스트림을 시작할 수 없습니다: %s",                 // StreamFailed
    "한동안 입력이 없습니다. %s초 후에 연결이 끊어집니다.",  // IdleWarning
    "나만의 게임",                                    // YourGames
    "귀하의 계정에서는 사용할 수 없습니다",                  // NotPlayable
    "클라우드 게이밍",                                 // TabGamePass
    "검색",                                       // TabSearch
    "게임 이름을 입력하세요",                      // SearchHint
    "게임을 찾을 수 없습니다.",                               // NoResults
    "%s 결과",                                   // ResultsCount
    "공간",                                        // KeySpace
    "삭제",                                       // KeyDelete
    "지우기",                                        // KeyClear
    "%s 게임",                                     // GamesCount
    "유형",                                         // KeyType
    "다른 지역 시도: %s",                    // TryingRegion
    "구매 가능",                              // AvailableToBuy
    "구매",                                           // BuyBadge
    "클라우드에서 플레이하려면 이 게임을 구매하세요",         // BuyToPlay
    "xbox.com 또는 Xbox 앱에서 구매하세요. 그러면 내 게임에 표시됩니다.", // BuyHint
    "스캔하여 상점 페이지를 엽니다",                   // ScanToBuy
    "%s에서 검색",                                  // SearchIn
    "무료",                                          // Free
    "숨기기",                                          // Hide
    "쇼",                                          // Unhide
    "숨겨진",                                        // HiddenSection
    "Square는 게임을 다시 보여줍니다",                     // HiddenHint
    "숨김: 이 탭 끝에 있는 숨김 아래에서 찾으세요.", // HiddenToast
    "다시 표시됨",                                   // UnhiddenToast
    "정렬: %s",                                      // SortLabel
    "최근순",                                  // SortRecent
    "AZ",                                           // SortAZ
    "콘솔로",                                    // SortConsole
    "정렬",                                          // SortHint
    "무료",                                          // FilterFree
    "최저 가격",                                  // FilterCheapest
    "모든 콘솔",                                  // FilterAllConsoles
    "1경기",                                        // OneGame
    "섹션",                                      // Sections
    "게임 목록 업데이트 중...",                     // UpdatingList
    "게임 메뉴",                                     // MenuTitle
    "통계",                                    // MenuStats
    "켜기",                                            // On
    "끄기",                                           // Off
    "스트림 해상도",                             // MenuResolution
    "게임 나가기",                                    // MenuLeave
    "대기 시간",                                       // StatLatency
    "비트레이트",                                       // StatBitrate
    "프레임 속도",                                    // StatFrameRate
    "패킷 손실",                                   // StatLoss
    "지역",                                        // StatRegion
    "디코딩",                                      // StatDecode
    "서버는 현재 품질을 유지할 수 있습니다",       // ResolutionNote
    "선명도",                                     // MenuSharpness
    "끄기",                                           // SharpOff
    "낮음",                                           // SharpLow
    "중간",                                        // SharpMedium
    "높음",                                          // SharpHigh
    "스틱 데드존",                               // Deadzone
    "진동 유발",                             // TriggerRumble
    "확인 버튼",                                // ConfirmButton
    "켜기",                                            // Activated
    "끄기",                                           // Deactivated
    "버전 %s 사용 가능",                          // UpdateAvailable
    "컨트롤러",                                   // Controllers
    "컨트롤러 %s 연결됨",                       // PadConnected
    "컨트롤러 %s 연결이 끊어졌습니다.",                    // PadDisconnected
    "블록 스무딩",                               // MenuDeband
    "이후 화면에",                               // StatOnScreen
    "연결 끊김: 다시 연결하는 중...",              // Reconnecting
    "다시 연결됨",                                   // Reconnected
    "라이트 바",                                     // LightBar
    "업스케일링",                                     // MenuUpscaler
    "AI(Anime4K)",                                  // UpscalerAi
    "무료로 플레이",                                  // FreeToPlay
    "xbox.com 또는 Xbox 앱(휴대폰으로 코드 스캔)에서 무료로 한 번 다운로드한 후 재생을 누르세요.", // FreeHint
    "스캔하여 무료로 받으세요",                          // ScanToGet
    "%s는 아직 귀하의 계정에 없습니다. 무료입니다. 페이지를 열고 받기를 선택한 다음 다시 시도하세요(1분 정도 걸릴 수 있음).", // NoEntitlementFree
    "귀하의 계정은 %s를 재생할 수 없습니다: 구독 중이 아니거나 구매하지 않았습니다.", // NoEntitlement
    "Xbox는 Xbox 콘솔 또는 삼성 TV에서만 %s를 스트리밍합니다.",
    "Xbox는 %s에서만 %s를 스트리밍합니다.",// DeviceTypeRestricted
    "내 콘솔",                                   // TabConsoles
    "켜기",                                            // ConsoleOn
    "자고",                                      // ConsoleSleeping
    "끄기",                                           // ConsoleOff
    "콘솔을 찾고 있습니다...",                  // ConsolesLoading
    "아직 Xbox를 찾을 수 없습니다.",                       // NoConsoles
    "화면, 게임, 앱 등 나만의 Xbox를 여기에서 플레이해 보세요.", // ConsolesHint
    "Xbox를 깨우는 중...",                        // WakingConsole
    "%s는 60초 이내에 깨우기 신호에 응답하지 않았습니다. 원격 기능이 켜져 있고 전원 모드가 절전 모드인지 확인하거나(절전 모드는 때때로 두 번째 시도가 필요함) Xbox를 켜거나 다시 시작한 후 다시 시도하십시오.", // WakeFailed
    "Xbox에서 동일한 Microsoft 계정으로 로그인하세요.", // ConsoleStep1
    "설정 > 장치 및 연결 > 원격 기능: 원격 기능을 켭니다.", // ConsoleStep2
    "설정 > 일반 > 전원 옵션: 절전을 선택하면 자동으로 깨어납니다.", // ConsoleStep3
    "Microsoft의 도움을 검색하세요.",                     // ScanForHelp
    "다시 검색",                                  // SearchAgain
    "Xbox 버튼",                                   // MenuXboxButton
    "스트림 종료",                                // MenuEndStream
    "스트림이 Xbox에서 종료되었습니다.",               // EndedOnXbox
    "다른 장치가 스트림을 대신했습니다.",            // EndedByOtherDevice
    "Xbox가 꺼졌습니다",                        // EndedXboxOff
    "%s가 요청을 받았지만 원격 재생이 시작되지 않았습니다. 다시 시작: 본체의 전원 버튼을 10초 동안 누르고 다시 켠 다음 다시 시도하세요.", // StreamingStuck
    "터치패드: 메뉴를 보려면 ↓를 스와이프하고, Xbox 버튼을 보려면 ↑를 스와이프하세요.", // GestureHint
    "FSR + 정리",                                // UpscalerFsrClean
    "AI + 정리",                                 // UpscalerAiClean
    "자동(%s)",                                     // DebandAuto
    "지금 업데이트하시겠습니까? 완료되면 앱이 자동으로 다시 시작됩니다.", // UpdatePrompt
    "지금 업데이트",                                    // UpdateNow
    "지금은 아님",                                       // NotNow
    "업데이트",                                       // Updates
    "최신(%s)",                               // UpToDate
    "%s 사용 가능: 업데이트",                          // UpdateReady
    "확인 중...",                                   // UpdateChecking
    "%s로 업데이트 중",                                // UpdatingTo
    "다운로드 중... %s",                             // UpdateDownloading
    "서명 확인 중...",                     // UpdateVerifying
    "설치 중...",                                 // UpdateInstalling
    "업데이트되었습니다. 다시 시작하는 중...",                        // UpdateRestarting
    "PSBox 업데이트됨: 앱을 다시 엽니다.",             // UpdateReopen
    "업데이트 실패: 변경된 사항이 없습니다.",            // UpdateFailed
    "게임 색상",                                   // LightBarGame
    "맞춤 색상",                                 // LightBarCustom
    "라이트 바 색상",                              // LightBarColour
    "왼쪽 스틱 또는 D패드: 색상 L2 / R2: 밝기", // ColourPickerHelp
    "빛",                                         // TriggerLight
    "중간",                                        // TriggerMedium
    "강한",                                        // TriggerStrong
    "맥스",                                           // TriggerMax
    "강도",                                     // TriggerIntensity
    "빈도",                                     // TriggerFrequency
    "낮음",                                           // FrequencyLow
    "높음",                                          // FrequencyHigh
    "L2 / R2를 눌러 느껴보세요. 게임이 더 깊을수록 더 강해집니다.", // TriggerTestHelp
    "레벨 %s",                                      // TriggerLevel
    "왼쪽 스틱",                                    // StickLeft
    "오른쪽 스틱",                                   // StickRight
    "스틱 위치",                                // StickPosition
    "게임이 얻는 것",                            // StickGameGets
    "L1 / R1: 스틱 선택 D패드 ← / →: 조정 스틱을 움직여 확인하세요", // StickTestHelp
    "저항",                                    // TriggerResistance
    "스타일",                                         // TriggerStyle
    "진동",                                     // StyleVibration
    "힘 펄스",                                  // StylePulses
    "모드",                                          // FilterMode
    "장르",                                         // FilterGenre
    "언어",                                      // FilterLanguage
    "모든 모드",                                     // ModeAll
    "싱글 플레이어",                                 // ModeSingle
    "온라인 멀티플레이어",                            // ModeOnlineMulti
    "온라인 협동",                                  // ModeOnlineCoop
    "로컬/분할 화면",                          // ModeLocal
    "모든 장르",                                    // GenreAll
    "모든 언어",                                  // LanguageAll
    "한국어",                                      // LanguageNoun
    "%s의 자막",                               // LangSubtitles
    "%s의 오디오",                                   // LangAudio
    "게임 설정",                                 // GameSettings
    "프로필",                                       // Profile
    "기본값",                                       // ProfileDefault
    "맞춤",                                        // ProfileCustom
    "기본값으로 재설정",                              // ResetToDefault
    "출판사",                                     // FilterPublisher
    "모든 게시자",                                // PublisherAll
    "인디 및 기타",                               // PublisherIndies
    "지금 놀고 있는 친구들",                           // FriendsPlayingNow
    "마이크",                                    // MenuMicrophone
    "음소거됨",                                         // MicMuted
    "활성",                                        // MicActive
    "오디오 출력",                                  // MenuAudioOutput
    "TV",                                            // AudioRouteTv
    "DualSense 스피커",                             // AudioRoutePad
    "문제 신고",                              // ReportProblem
    "휴대폰으로 스캔하세요. GitHub의 버그 양식이 열리고 채워집니다. 보내기 전에 검토하세요.", // ReportScan
    "여기에는 개인 데이터 없이 앱 버전, 오류 및 로그 줄이 포함됩니다.", // ReportIncludes
    "PSBox가 지난번에 예기치 않게 종료되었습니다.",           // CrashedLastTime
    "로그인 국가",                                // LoginCountry
    "꺼짐(이 콘솔의)",                           // LoginCountryOff
    "다른 국가로 로그인",                     // TryOtherCountry
    "xCloud는 선택한 국가에서 로그인한다는 메시지를 받게 됩니다. Microsoft는 이를 허용하지 않습니다. 사용에 따른 책임은 사용자 본인에게 있습니다. 그러면 게임이 멀리 떨어진 서버에서 제공될 수 있으며 지연 시간이 더 길어질 수 있습니다. 나중에 설정에서 변경할 수 있습니다.", // LoginCountryWarning
    "Xbox는 감지된 로그인 국가(InvalidCountry)를 거부했습니다. '다른 국가로 로그인'을 사용하고 국가를 선택하여 다시 시도하세요.",
    "Xbox는 로그인 요청을 너무 많이 받았습니다(HTTP 429). 다시 시도하기 전에 잠시 기다려 주세요.",
    "Xbox는 선택한 로그인 국가(%s)(InvalidCountry)를 거부했습니다. 연결 지역을 사용하려면 국가 선택을 끄세요.",
    "브라질",                                         // CountryBR
    "일본",                                          // CountryJP
    "한국",                                    // CountryKR
    "폴란드",                                         // CountryPL
    "미국",                                  // CountryUS
    "이 콘솔의 날짜와 시간이 잘못된 것 같아서(%s로 표시됨) 보안 연결이 거부되었습니다. 시스템 설정에서 수정한 후 다시 시도하세요.", // ClockWrong
    "보안 연결이 거부되었습니다. 네트워크(DNS 서버, 프록시 또는 필터)의 무언가가 Microsoft 사이트에 응답하고 있습니다. 그것 없이 시도한 다음 다시 시도하십시오.", // ConnectionIntercepted
    "이 콘솔의 날짜와 시간이 잘못된 것 같습니다(%s): 일부 콘텐츠를 로드할 수 없습니다. 시스템 설정에서 수정하세요.", // ClockWrongNotice
    "로그인을 콘솔에 저장할 수 없으므로 다음에 다시 요청됩니다. 신고해 주세요(설정 > △).", // SignInNotSaved
    "예상 대기 시간: %s s", // QueueSeconds
    "예상 대기 시간: %s분", // QueueMinutes
    "120 Hz 출력(VRR)", // HighRefresh
    "켜짐(게임 내)", // HighRefreshOn
    "불안정한 연결", // ConnectionUnstable
    "세션: %s", // SessionSummary
    "최대 비트 전송률", // BitrateCap
    "자동", // BitrateAuto
    "게임 볼륨", // GameVolume
    "키보드 : F12 이 메뉴 · 홈 Xbox 버튼", // MenuKeyHint
    "마우스 및 키보드", // FilterMouseKeyboard
    "마우스와 키보드", // MouseKeyboardSupport
    "키보드 및 마우스: 플레이어 %s", // KeyboardPlayer
    "당신은 대기열에 있습니다.", // InQueueNoEstimate
    "키보드 키", // KeyboardKeys
    "D 패드", // DPad
    "키나 마우스 버튼 누르기", // PressKey
    "%s는 앱에 의해 보관됩니다", // KeyReserved
    "변경", // ChangeKey
    "지우기", // ClearKey
    "마우스는 오른쪽 스틱을 움직이고 휠 노치는 삼각형을 누릅니다. F12(메뉴), 홈(Xbox 버튼) 및 1-4(플레이어)는 앱에 의해 유지됩니다.", // KeysHelp
    "자이로 조준", // Gyro
    "항상", // GyroAlways
    "조준 중 (L2)", // GyroAiming
    "자이로 강도", // GyroIntensity
    "이 컴퓨터의 날짜와 시간이 잘못된 것 같아서(%s로 표시됨) 보안 연결이 거부되었습니다. 시스템 설정에서 이를 수정한 후 다시 시도하십시오.", // ClockWrongPc
    "이 컴퓨터의 날짜와 시간이 잘못된 것 같습니다(%s): 일부 콘텐츠를 로드할 수 없습니다. 시스템 설정에서 이를 수정하십시오.", // ClockWrongNoticePc
    "꺼짐(이 컴퓨터의)", // LoginCountryOffPc
    "브라우저에서 열기", // OpenInBrowser
    "%s 사용 가능: 다운로드", // UpdateReadyPc
    "메뉴: START + BACK 또는 F12 · Xbox 버튼: 가이드 또는 홈", // GestureHintButtons
    "START + BACK 또는 F12: 이 메뉴 · 가이드 또는 홈: Xbox 버튼", // MenuButtonHint
    "디스플레이 모드", // DisplayMode
    "창", // DisplayWindow
    "전체 화면", // DisplayFullscreen
    "PSBox를 종료하시겠습니까?", // QuitTitle
    "종료", // QuitConfirm
    "컨트롤러 버튼", // ControllerButtons
    "%s 버튼을 누르세요", // PadPressButton
    "버튼 누락: %s. 각각에 버튼을 부여하거나 변경 사항을 재설정하거나 취소하십시오.", // PadMissing
    "변경사항 취소", // DiscardChanges
    "이는 게임에서만 볼 수 있습니다. 앱의 메뉴는 버튼을 그대로 유지합니다. 다른 사람이 사용하는 버튼을 선택하면 두 버튼이 서로 바뀝니다.", // PadHelp
    "계획", // FilterPlan
    "내 계획", // PlanMine
    "모든 계획", // PlanAll
    "게임 패스 %s에 포함됨", // IncludedWithPlan
    "터치패드를 마우스로 사용", // TouchpadMouse
    "즐겨찾기", // Favorites
    "즐겨찾기에 추가", // AddFavorite
    "즐겨찾기에서 제거", // RemoveFavorite
    "즐겨찾기에 추가됨", // AddedToFavorites
    "즐겨찾기에서 삭제됨", // RemovedFromFavorites
    "게임 언어", // GameLanguage
    "월별 클라우드 게임 한도에 도달했습니다.", // MonthlyLimitExceeded
    "남은 플레이 시간", // PlaytimeRemaining
    "%s 시간 남음", // HoursRemaining
    "2시간 미만 남음", // PlaytimeWarning
    "트리거 프로필", // TriggerProfile
    "표준", // TriggerProfileStd
    "슈터(헤어 트리거)", // TriggerProfileShooter
    "레이싱(ABS)", // TriggerProfileRacing
    "저장소 %s에 쓸 수 없습니다. 로그인 및 설정이 저장되지 않습니다.", // StorageNotWritable
    "앱의 일부 파일을 읽을 수 없습니다(%s). 여전히 작동하지만 안전을 위해 다시 설치하십시오.", // InstallIncomplete
    "FTP: 'chmod 777 %s'를 실행하거나 폴더를 삭제하고 다시 시작하세요.", // StorageFixHint
    "표시기 사용자 정의",                           // StatsCustomize
    "FPS 및 해상도",                               // StatsIndicatorFps
    "비트레이트",                                        // StatsIndicatorBitrate
    "지연 시간(RTT)",                                  // StatsIndicatorLatency
    "패킷 손실",                                    // StatsIndicatorLoss
    "네트워크 지터 그래프",                           // StatsIndicatorGraph
    "디코딩 및 디스플레이 대기 시간",                       // StatsIndicatorDelay
    "비디오 품질(QP)",                             // StatsIndicatorQp
    "마이크 상태",                              // StatsIndicatorMic
    "Microsoft에서 이 문제를 해결하려면 휴대폰에서 QR 코드를 스캔한 다음 Cross를 눌러 다시 시도하세요.",  // ScanQrToResolve
    "무료로 받기",                                       // ClaimFree
    "무료 라이센스 요청 중...",                       // Claiming
    "귀하의 계정에 게임이 추가되었습니다!",                    // ClaimSuccess
    "무료 게임 요청 실패: %s",                  // ClaimFailed
    "이 게임은 상점에서 무료가 아닙니다",             // ProductNotFree
    "무료 게임. Cross를 눌러 계정에 추가하고 플레이를 시작하세요.",  // FreeAcquireHint
    "Microsoft 서버에 대한 DNS 조회에 실패했습니다. PS5에서 Sony 업데이트를 차단하는 경우 인터넷 액세스를 유지하려면 기본 DNS를 로컬 IP로 설정하여 NanoDNS를 실행하고 있는지 확인하세요.", // DnsBlockedNanoDns
    "이 Microsoft 계정에는 아직 Xbox 프로필이 없습니다. 휴대폰이나 PC에서 xbox.com에 로그인하여 게이머태그를 설정한 다음 다시 시도하세요.", // XboxProfileMissing
    "대기열 준비 완료! 게임 시작 중...",                  // QueueReadyAlert
    "대기열 준비 차임벨",                              // QueueReadyNotification
    "플레이: %s",                                     // PlaytimePlayed
    "새로고침",                                        // RefreshLibrary
    "상쾌한 도서관...",                          // RefreshingLibrary
    "이 Xbox 계정은 정지되거나 금지되었습니다. 자세한 내용을 보려면 Enforcement.xbox.com을 방문하세요.", // XboxAccountBanned
    "Xbox Live는 이 계정의 국가 또는 지역에서 제공되지 않습니다.", // XboxRegionNotSupported
    "연령 확인 또는 약관 동의가 필요합니다. 브라우저에서 xbox.com에 로그인한 다음 다시 시도하세요.", // XboxAdultVerificationRequired
    "자녀 계정: 성인은 account.microsoft.com/family에서 Microsoft 가족에 이 계정을 추가해야 합니다.", // XboxChildAccountFamily
    "내 로그인 확인",                               // CheckSignIn
    "확인 실행",                                      // RunCheck
    "네트워크 테스트",                                   // NetworkTest
    "테스트 실행",                                       // RunTest
    "업적",                                   // Achievements
    "업적 없음",                                // NoAchievements
    "잠김",                                         // AchievementLocked
    "비밀 업적",                             // SecretAchievement
    "위시리스트",                                       // Wishlist
    "위시리스트에 추가",                                // AddWishlist
    "위시리스트에서 제거",                           // RemoveWishlist
    "위시리스트에 추가됨",                              // AddedToWishlist
    "위시리스트에서 삭제됨",                          // RemovedFromWishlist
    "%s 판매중입니다!",                                 // WishlistOnSale
    "%s가 Game Pass에 합류했습니다!",                           // WishlistInGamePass
    "프로젝트를 지원하세요",                            // SupportProject
    "PSBox 개발 지원",                      // SupportTitle
    "PSBox는 최고의 Xbox Cloud Gaming 경험을 PlayStation 5에 제공하기 위해 열정적으로 유지 관리되는 오픈 소스 프로젝트입니다. 앱을 즐기고 지속적인 개발, 빈번한 업데이트 및 새로운 기능을 지원하고 싶다면 Ko-Fi에서 커피 한 잔 사드리는 것을 고려해 보세요!", // SupportMessage
    "Ko-fi",                                          // SupportKoFi
    "지원하려면 휴대전화로 스캔하세요.",                // ScanToDonate
    "테스트 사운드",                                     // TestSound
    "위시리스트가 비어 있습니다",                              // WishlistEmpty
    // Loading tips
    "터치패드: 메뉴는 ↓(또는 터치패드 + 옵션)를 스와이프하고, Xbox 버튼은 ↑를 스와이프합니다.", // TipTouchpadMenu
    "콘솔에 연결된 USB 키보드 및 마우스는 활성화된 클라우드 게임에서 지원됩니다.", // TipKeyboardMouse
    "앱 라이브러리에서 직접 무료 게임, 체험판을 신청하고 스토어 프로모션을 찾아보세요.", // TipFreeStore
    "문제가 발생했나요? 자동 연결된 콘솔 로그가 있는 QR 코드를 스캔하려면 버그 보고서를 엽니다.", // TipBugReportQr
    "프로젝트가 재미있나요? 설정 탭에서 Ko-fi를 통해 향후 개발을 지원하세요!", // TipSupportKofi
    "프레임 지연 시간을 줄이고 응답을 부드럽게 하려면 설정에서 120 Hz 디스플레이 출력을 활성화하세요.", // Tip120HzVideo
    "설정에서 DualSense 스틱 데드존을 보정하여 스틱 드리프트를 제거하고 정밀도를 향상시킵니다.", // TipAnalogDeadzone
    "파티 및 멀티플레이어 게임 음성 채팅을 위해 DualSense 내장 마이크를 사용하세요.", // TipDualSenseMic
    "키보드 및 마우스 지원 게임에서 DualSense 터치패드 표면을 마우스 포인터로 사용", // TipTouchpadMouse
    "DualSense 모션 센서로 무기 조준을 미세 조정하려면 설정에서 자이로 조준을 활성화하세요.", // TipGyroAiming
    "AMD FSR 업스케일링 및 선명도 필터는 스트리밍 중에 시각적 선명도와 디테일을 향상시킵니다.", // TipFSRUpscaling
    "깨끗한 화질을 위해 설정에서 스트리밍 비트 전송률 한도를 최대 45Mbps로 조정하세요.", // TipCustomBitrate
    "Xbox 업적은 플레이하는 동안 기본 PlayStation 5 트로피로 자동 잠금 해제됩니다.", // TipNativeTrophies
    "게임 세부 정보 화면에서 게임별로 기본 트로피 추적을 켜거나 끕니다.", // TipPerGameTrophies
    "SmartGlass WebUI에 액세스하려면 휴대폰이나 PC 브라우저에서 http://[console-ip]:8080를 엽니다.", // TipSmartGlassWebUI
    "애플리케이션을 종료하지 않고 한 번의 클릭으로 무료 게임 라이선스와 데모를 직접 청구하세요.", // TipClaimFreeStore
    "설정 메뉴에서 게임별로 컨트롤러 버튼을 개별적으로 사용자 정의하고 다시 매핑하세요.", // TipButtonRemap
    "부팅 로딩 화면 없이 영구 로컬 캐시에서 라이브러리가 즉시 로드됩니다.", // TipInstantResume
    "게임 플레이 중에 터치패드를 아래로 스와이프하여 볼륨, 비트 전송률, 스트리밍 설정을 조정하세요.", // TipInGameMenu
    "백그라운드 델타 동기화를 통해 카탈로그와 서가 목록이 자동으로 업데이트됩니다.", // TipBackgroundSync
    "로프트를 방문하여 방을 장식하고, 미니게임을 플레이하고, 덱을 만드세요.", // TipVisitLoft
    "듀얼 스크린 Android 기기에서는 터치 컨트롤과 빠른 패널이 하단 디스플레이에 표시됩니다.", // TipAndroidDualScreen
    "LG webOS에서는 설정에는 원격 노란색/메뉴/0 버튼을, 탭에는 Ch+/Ch-를, 섹션에는 Rew/FF를 사용하세요.", // TipWebOsRemote
    "데스크톱에서는 하위 탭에 Q/E를, 섹션에 Z/C를, 확인하려면 Enter를, 돌아가려면 Esc를 사용하세요.", // TipDesktopShortcuts
    // Settings descriptions
    "클라우드 게임에서 애플리케이션 인터페이스의 언어와 기본 오디오 및 자막을 변경합니다.", // SettingDescLanguage
    "최대 스트리밍 비디오 해상도(1080p, 720p 또는 최고 사용 가능)를 설정합니다. 다음 출시부터 적용됩니다.", // SettingDescResolution
    "스트리밍을 위한 Microsoft 데이터 센터 지역을 선택합니다(자동 또는 특정 지역). 다음 출시부터 적용됩니다.", // SettingDescRegion
    "스틱 드리프트 및 의도하지 않은 움직임을 방지하기 위해 DualSense 아날로그 스틱의 내부 데드존을 조정합니다.", // SettingDescDeadzone
    "DualSense L2 및 R2 적응형 트리거에서 임펄스 트리거 진동 에뮬레이션을 활성화하거나 비활성화합니다.", // SettingDescTriggerRumble
    "Cross(서양식)와 Circle(일본식) 사이에서 확인 및 뒤로 버튼 레이아웃을 전환합니다.", // SettingDescConfirmButton
    "탐색 및 게임 플레이 중에 라이트 바 색상과 DualSense 컨트롤러의 동작을 구성합니다.", // SettingDescLightBar
    "PC 없이 콘솔에서 직접 공식 앱 업데이트를 확인하고 자동으로 설치합니다.", // SettingDescUpdates
    "다른 지역을 통해 Xbox 계정에 로그인하여 대체 카탈로그에 액세스할 수 있습니다.", // SettingDescLoginCountry
    "디스플레이 지연을 줄이고 입력 대기 시간을 줄이기 위해 콘솔에서 120 Hz 비디오 출력을 활성화합니다.", // SettingDescHighRefresh
    "네트워크에 맞게 최대 비트 전송률을 5~75 Mbps(1 Mbps 단위)로 조절합니다. 마지막 위치(자동)는 서비스 프로필 기본 한도를 사용합니다.", // SettingDescBitrateCap
    "게임 스트리밍 세션 중에 재생되는 마스터 오디오 볼륨 레벨을 조정합니다.", // SettingDescGameVolume
    "게임 플레이 중에 USB 또는 Bluetooth 키보드 키를 해당 Xbox 컨트롤러 버튼에 매핑합니다.", // SettingDescKeyboardKeys
    "지원되는 데스크탑 플랫폼에서 창 모드와 전체 화면 디스플레이 모드 간을 전환합니다.", // SettingDescDisplayMode
    "연결된 컨트롤러의 모든 버튼과 축에 대한 응답 테스트 및 보정 화면을 엽니다.", // SettingDescControllerButtons
    "DualSense 모션 센서를 활성화하여 슈팅 게임 및 액션 게임에서 아날로그 조준을 지원합니다.", // SettingDescGyro
    "xCloud 대기열의 대기가 끝나고 게임이 준비되면 독특한 차임벨을 재생합니다.", // SettingDescQueueReady
    "Xbox 라이브 로그인에 대한 전체 진단을 실행하여 액세스 토큰, 프로필 및 구독을 확인합니다.", // SettingDescCheckSignIn
    "여러 글로벌 지역의 클라우드 게임 데이터 센터에 대한 핑(RTT) 및 지터를 측정합니다.", // SettingDescNetworkTest
    "Ko-fi를 통해 개발자를 지원하고 프로젝트를 적극적으로 유지 관리하는 데 도움이 되는 QR 코드를 표시합니다.", // SettingDescSupportProject
    "새로운 소식",                                     // WhatsNew
    "새로운 소식",                                     // WhatsNewTitle
    "컨트롤러 스피커",                             // PadSpeakerVolume
    "음소거",                                           // Mute
    "웹 컨트롤",                                    // WebControlTitle
    "휴대전화에서 연결",                        // WebControlSubtitle
    "동일한 Wi-Fi에 연결하여 검색을 입력하고, 버튼을 다시 매핑하고, 휴대폰을 가상 컨트롤러로 사용하고, 문제를 보고하고, 로그를 확인하세요.", // WebControlDesc
    "비디오 디코더",                                  // VideoDecoder
    "하드웨어(권장)",                         // VideoDecoderHw
    "소프트웨어(CPU)",                                 // VideoDecoderSw
    "하드웨어 디코딩(PS5의 libSceVideodec2, 데스크톱의 HWAccel) 또는 CPU 소프트웨어 디코딩을 선택합니다.", // SettingDescVideoDecoder
    "오디오-햅틱",                               // AudioHaptics
    "저주파 게임 오디오를 DualSense 햅틱 럼블 킥으로 변환합니다.", // SettingDescAudioHaptics
    "터치패드 단축키",                             // TouchpadShortcuts
    "DualSense 터치패드에서 스와이프 동작과 왼쪽/오른쪽 클릭 동작을 구성합니다.", // SettingDescTouchpadShortcuts
    "위로 스와이프(↑)",                                   // TouchpadSwipeUp
    "아래로 스와이프(↓)",                                 // TouchpadSwipeDown
    "왼쪽으로 스와이프(←)",                                 // TouchpadSwipeLeft
    "오른쪽으로 스와이프(→)",                                // TouchpadSwipeRight
    "왼쪽 클릭",                                     // TouchpadClickLeft
    "마우스 오른쪽 버튼 클릭",                                    // TouchpadClickRight
    "장애인",                                       // TouchpadActNone
    "게임 내 메뉴",                                   // TouchpadActGameMenu
    "Xbox 버튼",                                    // TouchpadActXboxButton
    "통계 전환",                                   // TouchpadActToggleStats
    "마이크 음소거/음소거 해제",                                // TouchpadActToggleMic
    "사이클 자이로 모드",                                // TouchpadActCycleGyro
    "사이클 트리거 프로필",                          // TouchpadActCycleTrigger
    "터치패드 + 옵션은 항상 게임 내 메뉴를 엽니다.", // TouchpadHelp
    "기본 설정 복원",                       // ResetSettings
    "모든 설정을 공장 기본값으로 복원합니다. 확인하려면 Cross를 5초 동안 누르세요.", // SettingDescResetSettings
    "설정이 공장 기본값으로 복원되었습니다.",         // SettingsResetNotice
    "재설정하려면 길게 누르세요.",                                  // HoldToReset
    "라이브러리가 이미 최신 상태입니다.",                  // LibraryUpToDate
    "라이브러리 업데이트됨(%s 새 게임)",                 // LibraryUpdatedCount
    "라이브러리가 불완전합니다. 다시 시도하세요.",               // LibraryIncomplete
    "오프라인 모드",                                   // OfflineMode
    "미리보기 기능(xCloud)",                      // PreviewFeatures
    "Game Pass가 없는 계정에 대해 미리 보기 클라이언트 기능과 광고 지원 무료 플레이 클라우드 스트리밍을 활성화합니다.", // SettingDescPreviewFeatures
    "클라우드 스트리밍을 위해서는 Xbox Game Pass Ultimate가 필요합니다.", // GamePassRequired
    "대기열에 있음(%s를 기다리는 대기 시간 불확정 •)", // InQueueIndeterminate
    "대기열에 있음(예상 대기: %s • %s를 기다리는 중)", // InQueueEstimated
    "Xbox가 Fortnite에 대한 액세스를 거부했습니다(NoEntitlement). 동일한 계정으로 QR 코드를 사용하여 게임을 실행하여 액세스 권한을 확인한 후 PSBox에서 다시 시도해 보세요.", // FortniteAccessDenied
    "Xbox가 이 게임을 스트리밍하기 위한 액세스를 거부했습니다. 게임이 미리 보기로 제공되는 경우 PSBox 설정 > 내 로그인 확인 또는 xbox.com/play의 프로필에서 미리 보기 기능을 활성화하세요.", // F2pPreviewRequiredDesc
    "Xbox가 이 게임을 스트리밍하기 위한 액세스를 거부했습니다. 미리 보기로 제공되는 게임의 경우 PSBox 설정 > 내 로그인 확인 또는 xbox.com/play의 프로필에서 미리 보기 기능이 활성화되어 있는지 확인하세요.", // F2pPreviewAccountNeededDesc
    "플레이어",                                    // MenuPlayer
    "스트럼", // MenuStrum
    "키워서 스타파워를", // MenuTilt
    "귀하의 Xbox 계정이 클라우드 게임 시간 제한에 도달했습니다. xbox.com에서 영업시간을 확인하세요. 가능하다면 더 많은 시간을 구매하거나, 구독을 업그레이드하거나, 허용량이 갱신될 때까지 기다리세요.", // CloudTimeUp
    "잠시 후 입력 없이 스트림이 종료되었습니다.", // EndedIdle
    "%s 왼쪽", // CloudTimeLeft
    "%s의", // CloudTimeOf
    "무제한 클라우드 시간", // CloudTimeUnlimited
    "%s분의 세션(광고 포함 무료)", // CloudTimeFreeTier
    "이번 달 남은 Xbox 클라우드 게임 시간 중 %s", // CloudTimeWarn
    "트로피 동기화",                                  // SyncTrophies
    "계정의 모든 Xbox 업적을 동기화하고 일치하는 트로피를 PlayStation 프로필에 수여합니다.", // SettingDescSyncTrophies
    "동기화",                                           // RunSyncTrophies
    "동기화 완료: %s 타이틀 전반에 걸쳐 %s 트로피가 귀하의 프로필에 수여되었습니다!", // TrophiesSyncedToast
    "트로피 동기화 경고",                            // TrophiesDisclaimerTitle
    "트로피 변환을 활성화하면 트로피가 PlayStation 프로필에 직접 추가됩니다. 이 계정을 PlayStation 네트워크에 연결하면 동기화로 인해 계정이 금지될 수 있습니다. 오프라인/로컬 프로필에서만 활성화하거나 PSN에 연결할 계획이 없는 경우에만 활성화하십시오.", // TrophiesDisclaimerBody
    "나는 이해한다",                                   // TrophiesDisclaimerAware
    "취소",                                         // TrophiesDisclaimerCancel
    "동기화된 트로피 제거",                         // RemoveTrophies
    "이 로컬 프로필에서 PSBox가 추가한 모든 트로피를 제거하여 금지 위험을 제거합니다. Xbox 계정에서 언제든지 다시 동기화할 수 있습니다.", // SettingDescRemoveTrophies
    "동기화된 트로피를 제거하시겠습니까?",                        // RemoveTrophiesConfirmTitle
    "이 프로필에 PSBox가 추가한 로컬 트로피 패키지가 삭제됩니다. 귀하의 업적은 Microsoft/Xbox 계정에 안전하게 보관됩니다.", // RemoveTrophiesConfirmBody
    "제거",                                         // RemoveTrophiesConfirm
    "이 프로필에서 %s 트로피 제목을 제거했습니다.",  // TrophiesRemovedToast
    "업적 동기화 중...",                        // SyncingTrophies
    "스트림 다시 로드",                                  // ReloadStream
    "무제한",                                      // BitrateUnlimited
    "FPS 리미터",                                    // FpsLimit
    "무제한",                                      // FpsUnlimited
    "원활한 프레임 속도를 유지하기 위해 스트림 프레젠테이션 프레임 속도를 제한합니다.", // SettingDescFpsLimit
    "일반",                                        // MenuTabGeneral
    "기타", // MenuTabGuitar
    "탭",                                            // MenuTabLabel
    "탭",                                           // MenuTabsLabel
    "설정이 저장되었습니다.",                                 // SettingsSavedToast
    "게임 설정이 저장되었습니다",                            // GameSettingsSavedToast
    "PSBox: 보안 연결을 사용할 수 없습니다.",          // SecureConnUnavailableToast
    "트로피 동기화 실패: %s",                         // TrophySyncFailedToast
    "원격 측정 활성화",                              // TelemetryOnToast
    "원격 측정이 비활성화되었습니다.",                             // TelemetryOffToast
    "마이크가 음소거되었습니다.",                               // MicMutedToast
    "마이크가 음소거 해제됨",                             // MicUnmutedToast
    "자이로스코프 교정",                          // GyroCalibrationTitle
    "교정 중에는 컨트롤러를 편평하고 고정된 표면에 놓습니다.", // GyroCalibratingPrompt
    "센서 교정 중... (%s)",                    // GyroCalibratingProgress
    "안정성 측정 및 영점 센서 바이어스...", // GyroCalibratingDesc
    "교정이 성공적으로 완료되었습니다.",             // GyroCalibratedSuccess
    "자이로스코프에 드리프트 보정이 적용되었습니다.",        // GyroCalibratedSuccessDesc
    "프로필에 설정이 저장되었습니다.",                     // GyroCalibratedSaved
    "보정 실패 - 움직임이 감지됨",         // GyroCalibratedFailed
    "센서를 읽는 동안 컨트롤러가 움직였습니다.",    // GyroCalibratedFailedDesc
    "컨트롤러를 평평한 표면에 가만히 두고 다시 시도해 보세요.", // GyroCalibratedRetry
    "자이로스코프 교정",                            // GyroCalibrateAction
    "수평 감도: %s%",                   // GyroYawSens
    "수직 감도: %s%",                     // GyroPitchSens
    "자이로스코프 위치",                             // GyroSensorPos
    "게임 입력 수신됨",                            // GyroGameOutput
    "전반적인 감도",                            // GyroSensitivityIntensity
    "수평 감도",                         // GyroYawSensitivity
    "수직 감도",                           // GyroPitchSensitivity
    "자이로스코프 교정",                          // GyroCalibration
    "보정 중... %s%",                            // GyroCalibratingPct
    "성공적으로 보정되었습니다!",                       // GyroCalibratedSuccessShort
    "실패: 가만히 있어라",                             // GyroCalibratedFailedShort
    "데모 모드(자동)",                          // GyroDemoMode
    "테스트를 위해 컨트롤러를 이동합니다. 화살표를 사용하여 수평/수직 감도를 조정합니다.", // GyroTestHelp
    "게임 반응",                                // GyroGameResponse
    "응답 시작",                               // GyroCurveStart
    "곡선",                                        // GyroCurveShape
    "수평 반전",                            // GyroInvertX
    "수직 반전",                              // GyroInvertY
    "선형",                                       // GyroPresetLinear
    "부드러운",                                       // GyroPresetSmooth
    "지수",                                  // GyroPresetExponential
    "맞춤",                                       // GyroPresetCustom
    "당신의 전화번호",                                 // GyroYourNumbers
    "게임 반응 보정", // GyroAutoCal
    "시작", // GyroAutoCalStart
    "게임 반응 보정", // GyroAutoCalTitle
    "앱은 약 40초 동안 카메라를 스스로 회전시키며 이 게임이 스틱에 어떻게 반응하는지 읽습니다. 자이로 조준은 모든 속도에서 손을 따라갑니다.", // GyroAutoCalIntro
    "1. 자이로를 사용할 때는 현재 상태대로 사용하십시오. 무기를 손에 들고 안전한 곳에서 사용하십시오.", // GyroAutoCalStep1
    "2. 상세한 풍경(건물, 나무)을 바라보세요. 하늘, 평범한 벽, 어둠을 피하세요.", // GyroAutoCalStep2
    "3. 게임 자체 메뉴를 닫고 시작을 선택한 다음 컨트롤러에서 손을 뗍니다.", // GyroAutoCalStep3
    "4. 아무 버튼이나 누르면 취소됩니다. 결과를 수락할 때까지 아무 것도 변경되지 않습니다.", // GyroAutoCalStep4
    "보정을 위해 플레이하는 동안 게임 메뉴에서 조준하는 자이로를 엽니다.", // GyroAutoCalOnlyInGame
    "게임 반응 보정 중... %s% - 모든 버튼이 취소됩니다.", // GyroAutoCalRunning
    "결과", // GyroAutoCalResult
    "측정됨", // GyroAutoCalMeasured
    "현재", // GyroAutoCalCurrent
    "게임의 수직 속도, 수평 속도", // GyroAutoCalVertical
    "적용", // GyroAutoCalApply
    "다시 시도하세요", // GyroAutoCalRetry
    "카메라가 움직이지 않았습니다. 게임 메뉴를 닫고 다시 시도해 보세요.", // GyroAutoCalFailNoMotion
    "사진을 읽을 수 없습니다. 세밀하고 조명이 밝은 풍경을 바라보고 다시 시도해 보세요.", // GyroAutoCalFailUnreadable
    "판독값은 하나의 곡선을 따르지 않습니다. 다른 플레이어로부터 멀리 떨어져 가만히 서서 다시 시도하세요.", // GyroAutoCalFailNoFit
    "교정이 취소되었습니다.", // GyroAutoCalCancelled
    "이 게임이 어떻게 스틱을 카메라 속도로 바꾸는가. 하나를 선택하고, 이 게임을 보정하거나, 숫자를 설정하세요. \"커스텀\"은 이 게임에서만 유지됩니다.", // GyroHelpPreset
    "컨트롤러가 테이블 위에 놓여 있는 상태에서 센서의 드리프트를 읽습니다. 컨트롤러를 정지한 상태에서 조준이 저절로 움직이는 경우에 사용하십시오.", // GyroHelpCalibrate
    "약 40초 동안 카메라를 스스로 돌려서 이 게임의 반응을 측정합니다. 시작하기 가장 좋은 곳.", // GyroHelpAutoCal
    "컨트롤러와 반대 방향(왼쪽 및 오른쪽)으로 조준을 돌립니다.", // GyroHelpInvertX
    "컨트롤러가 아래로 기울어지면 조준이 올라가고, 반대 방향으로는 조준이 올라갑니다.", // GyroHelpInvertY
    "모든 속도에서 컨트롤러를 동일하게 회전할 때 목표가 얼마나 멀리 회전하는지입니다. 전체적으로 너무 빠르거나 너무 느립니다. 여기에서 변경하세요.", // GyroHelpIntensity
    "전체 감도 외에 왼쪽과 오른쪽만 가능합니다.", // GyroHelpYaw
    "위아래로만 가능합니다. 많은 게임이 수평보다 수직으로 느리게 회전합니다.", // GyroHelpPitch
    "카메라가 움직이기 전에 게임이 무시하는 스틱의 양입니다. 떨림이나 정지 상태에서 기어가는 것을 목표로 삼으십시오. 낮추십시오. 조준을 움직이지 않는 작은 수정: 조준을 높이세요.", // GyroHelpCurveStart
    "빠른 회전에 비해 느린 회전이 얼마나 증가합니까? 미세한 수정 시 불안한 조준: 낮추세요. 느린 것은 무겁게 변하고 빠른 것은 발사됩니다. 올리십시오.", // GyroHelpCurveExp
    "게임 내 테스트", // GyroLiveTest
    "전체보기", // GyroLiveTestOff
    "L2를 잡고 조준하세요. 조정하는 동안 게임이 자이로를 따라갑니다. (실험적)", // GyroLiveHint
    "비디오 품질",                                  // StatVideoQuality
    "Xbox 가이드 메뉴를 열거나 Xbox 버튼을 게임에 보냅니다.", // MenuDescXboxButton
    "성능, 네트워크, 지연 시간 오버레이를 구성하고 화면에 표시합니다.", // MenuDescStats
    "AMD FSR 및 깨끗한 가장자리와 같은 이미지 업스케일링 및 재구성 필터를 적용합니다.", // MenuDescUpscaler
    "비디오 스트림에 적용되는 선명화 필터의 강도를 조정합니다.", // MenuDescSharpness
    "어두운 게임 장면에서 밴딩 아티팩트와 색상 그라데이션을 줄입니다.", // MenuDescDeband
    "클라우드 세션을 닫지 않고 WebRTC 스트림 연결을 다시 설정합니다.", // MenuDescReloadStream
    "현재 클라우드 게임을 종료하고 홈 화면으로 돌아갑니다.", // MenuDescLeave
    "Xbox 콘솔에서 원격 플레이를 종료하고 홈 화면으로 돌아갑니다.", // MenuDescEndStream
    "이 가상 플레이어 슬롯을 작동하는 물리적 컨트롤러 입력을 할당합니다.", // MenuDescPlayer
    "기타: 프렛을 잡고 치는 경우에만 프렛이 게임에 도달합니다(Guitar Hero에서와 같이). 꺼짐: 프렛만 연주됩니다.", // MenuDescStrum
    "기타를 들어올리면(목을 위로) 백처럼 스타 파워(오버드라이브)가 켜집니다. 노래 중간에 발사되지 않으면 더 민감하게 만드십시오.", // MenuDescTilt
    "Fortnite에서 설정 > 컨트롤러 > Fortnite Festival을 바인딩하세요.", // GuitarBindTitle
    "레인", // GuitarBindLane
    "오버드라이브", // GuitarBindOverdrive
    "Strum on: 메뉴에서 프렛은 A B Y X입니다. 녹색(A, 오버드라이브)은 스트럼 없이 빠르게 탭하는 것뿐입니다.", // GuitarBindStrumOn
    "스트럼 오프: 누르는 대로 프렛이 연주됩니다.", // GuitarBindStrumOff
    "이 프렛이 보내는 버튼을 선택하세요(A 또는 ◀ ▶ 변경). Fortnite에서는 레인을 동일한 버튼에 바인딩합니다.", // MenuDescGuitarBind
    "기본 버튼 복원", // GuitarBindReset
    "레인과 오버드라이브를 이 스트럼 모드의 기본 버튼(켜기 또는 끄기)에 다시 설정합니다.", // MenuDescGuitarReset
    "Wi-Fi 패킷 보유", // WifiHoldPill
    "2분 안에 Wi-Fi 보유 패킷 %s×: 라우터의 5GHz 채널을 변경하거나 케이블을 사용합니다.", // WifiHoldTip
    "인식되지 않은 USB 컨트롤러(%s): 각 버튼을 천천히 한 번씩 누릅니다. 지원을 추가할 수 있도록 로그로 이동합니다.", // UsbXrayNotice
    "덜 민감한", // TiltLess
    "보통", // TiltNormal
    "매우 민감함", // TiltMore
    "컨트롤러 스피커를 통해 재생되는 사운드의 볼륨 레벨을 조정합니다.", // MenuDescPadSpeakerVolume
    "스티어링 휠(왼쪽 스틱)",                     // GyroSteering
    "스티어링 휠(R2)",                             // GyroSteeringDrive
    "매장 국가", // StoreCountry
    "자동(로그인 국가)", // StoreCountryAuto
    "매장 가격 및 무료 혜택에 사용되는 국가를 선택합니다. 스트리밍 서버는 변경되지 않습니다.", // SettingDescStoreCountry
    "페어링 코드가 클립보드에 복사되었습니다.", // SignInCodeCopied
    "복사하려면 코드를 클릭하거나 탭하세요.", // SignInClickToCopy
    "화면 컨트롤",                                                             // TouchOverlay
    "불투명도를 제어합니다",                                                               // TouchOpacity
    "썸스틱 반전",                                                             // TouchInvertSticks
    "컨트롤 맞춤설정",                                                             // TouchLayoutStudio
    "컨트롤러 진동",                                                           // Vibration
    "가상 화면 터치 컨트롤을 표시하거나 숨깁니다.",                               // SettingDescTouchOverlay
    "화면 버튼의 투명도를 조정합니다.",                                 // SettingDescTouchOpacity
    "가상 썸스틱의 수직 축을 반전시킵니다.",                              // SettingDescTouchInvertSticks
    "화면 컨트롤을 재정렬하고 사용자 정의할 수 있는 편집기를 엽니다.",                // SettingDescTouchLayoutStudio
    "컨트롤러 럼블 진동을 활성화하거나 비활성화합니다.",                               // SettingDescVibration
    "스트리밍 중에 마이크를 음소거하거나 음소거 해제합니다.",                             // MenuDescMicrophone
    "버튼을 드래그하여 위치를 변경하세요 | 클러스터를 이동하려면 ABXY 중심을 탭하세요.",                // TouchStudioBanner
    "저장",                                                                           // Save
    "브라우저를 열어 로그인하세요.",                                                        // SignInOpenBrowser
    "브라우저에서 열려면 여기를 탭하거나 A를 누르세요.",                                         // SignInOpenBrowserHint
    "인터페이스 및 텍스트 크기",                                                          // UiScale
    "일반(100%)",                                                                  // UiScaleNormal
    "대형 (115%)",                                                                   // UiScaleLarge
    "특대형 (130%)",                                                             // UiScaleExtraLarge
    "TV, 핸드헬드 및 휴대폰에서 더 쉽게 읽을 수 있도록 메뉴, 텍스트 및 목록 행의 크기를 조정합니다.", // SettingDescUiScale
    "로프트 탭을 표시하고 로프트 백그라운드 서비스를 활성화합니다.", // LoftSettingDescription
    "부드러운 모션 60 FPS(베타)", // SmoothMotion
    "프레임 사이에 프레임을 추가하여 60에서 30FPS 게임을 표시합니다. 약간의 입력 지연이 추가됩니다. 빠른 텍스트가 흔들릴 수 있습니다.", // SettingDescSmoothMotion
    "로프트에서 기다려", // WaitInLoft
    "세트 #01 • 출시", // TcgLaunch
    "왕국의 연대기", // TcgChronicles
    "10장의 독점 파노라마 풀아트 카드를 포함하여 불, 얼음, 자연, 빛, 그림자를 아우르는 100장의 수집 가능한 카드!", // TcgSetDescription
    "부스터 상점 방문", // TcgGoShop
    "AI와의 결투", // TcgAI
    "로컬 결투", // TcgLocal
    "온라인 결투", // TcgOnline
    "부스터 상점", // TcgBoosters
    "덱 빌더", // TcgBuilder
    "앨범", // TcgAlbum
    "견습생", // TcgApprentice
    "기사", // TcgKnight
    "대마법사", // TcgArchmage
    "AI 난이도", // TcgDifficulty
    "이용 불가", // TcgUnavailable
    "[Arrows] • [X / Enter] 탐색 확인", // TcgNav
    "[O / Esc] 로프트 떠나기", // TcgExit
    "당신의 컬렉션", // TcgCollection
    "희귀 확률", // TcgOdds
    "불", // TcgFire
    "얼음", // TcgFrost
    "자연", // TcgNature
    "빛", // TcgLight
    "그림자", // TcgShadow
    "공통", // TcgCommon
    "흔하지 않은", // TcgUncommon
    "희귀", // TcgRare
    "에픽", // TcgEpic
    "전설적인", // TcgLegendary
    "개봉한 팩: %s", // TcgOpened
    "부스터 1개 열기 · %s 카드 · %s 골드", // TcgBuyPack
    "Stripe을 통해 프로젝트를 안전하게 지원하고 계정에 자동으로 PSBox Gold를 받으세요.", // TcgSupportGold
    "지원사업", // TcgSupportCta
    "공식 지원", // TcgSupportBadge
    "자동 재연결", // AutoReconnect
    "세션이 종료되면 같은 게임을 다시 대기열에 등록하세요.", // SettingDescAutoReconnect
    "세션 및 타이머", // SessionPanel
    "타이머 표시", // ShowSessionClock
    "타이머 크기", // ClockTextSize
    "타이머 위치", // ClockPlacement
    "타이머 불투명도", // ClockTransparency
    "일반 설정 사용", // InheritSession
    "이 세션 다시 연결 비활성화", // SkipRestart
    "플레이 시간", // SessionPlayed
    "남은 시간", // SessionLeft
    "알 수 없음", // UnknownTime
    "작은", // ClockSmall
    "중간", // ClockMedium
    "대형", // ClockLarge
    "왼쪽 위", // TopLeft
    "상단 중앙", // TopCenter
    "오른쪽 상단", // TopRight
    "왼쪽 하단", // BottomLeft
    "하단 중앙", // BottomCenter
    "오른쪽 하단", // BottomRight
    "남은 세션 시간을 언제 표시할지 선택합니다.", // ClockHelp
    "미리보기", // SessionPreview
    "지난 5분", // ClockLastFive
    "전체 세션", // ClockWholeSession
    "숫자 색상", // ClockDigitColor
    "화이트", // ClockWhite
    "노란색", // ClockYellow
    "녹색", // ClockGreen
    "청록색", // ClockCyan
    "블루", // ClockBlue
    "오렌지", // ClockOrange
    "핑크", // ClockPink
    "빨간색", // ClockRed
    "타이머 스타일", // ClockStyle
    "클래식 배경", // BasicFillLabel
    "클래식 배경 불투명도", // BasicAlphaLabel
    "클래식", // SkinClassic
    "크리스탈", // SkinCrystal
    "점수판", // SkinScore
    "최소", // SkinMinimal
    "숯", // FillCarbon
    "미드나잇 블루", // FillNavy
    "매화", // FillPlum
    "숲", // FillForest
    "부르고뉴", // FillBurgundy
    "타이머 동작(5초)", // PeekLabel
    "재생 중에 오른쪽으로 스와이프하면 5초 동안 세션 타이머가 표시됩니다.", // PeekHelp
    "오로라", // SkinAurora
    "레이더", // SkinRadar
    "엠버", // SkinEmber
    "바다", // SkinOcean
    "궤도", // SkinOrbit
    "사쿠라", // SkinSakura
    "외관", // SessionAppearance
    "이 기기의 날짜와 시간이 잘못된 것 같아서(%s로 표시됨) 보안 연결이 거부되었습니다. 시스템 설정에서 이를 수정한 후 다시 시도하십시오.", // ClockWrongDevice
    "이 기기의 날짜와 시간(%s)을 확인하세요.", // ClockWrongNoticeDevice
    "Microsoft 서버에 대한 DNS 조회에 실패했습니다. 탈옥된 PS4에서 45.56.67.85 또는 62.210.38.117을 기본 DNS로 사용해 보세요. login.microsoftonline.com이 확인되는지 확인한 후 다시 시도하세요.", // DnsLookupFailedPs4
    "미리보기 기능 활성화", // EnablePreview
    "미리보기 요청이 승인되었습니다.", // PreviewVerified
    "미리보기를 확인할 수 없습니다.", // PreviewUnconfirmed
    "미리보기 설정을 저장할 수 없습니다.", // PreviewSaveFailed
    "%s에서 미리보기를 다시 시도해 보세요.", // PreviewRetryIn
    "게임 패스 프리미엄 또는 얼티밋. 게임을 구매하면 광고와 함께 스트리밍할 수 있습니다.", // ModernWarfareIIICloudAccess
    "런처 열기", // OpenCallOfDutyLauncher
    "개별 게임 및 모드에는 구매 또는 구독이 필요할 수 있습니다.", // CallOfDutyLauncherAccess
    "자동 문제 보고서", // AutomaticReports
    "중요한 항목이 제거된 진단 및 세션 로그를 자동으로 보냅니다.", // SettingDescAutomaticReports
    "30분 무료 세션이 종료되었습니다. 다시 대기열에 등록할 수 있습니다.", // FreeSessionEnded
    "Xbox Cloud Gaming는 현재 이 지역에서 이 게임에 사용할 수 있는 서버가 없습니다(PSBox가 아닌 서비스 측 문제). 나중에 다시 시도하거나 설정에서 지역을 전환하세요.", // XboxContentOffline
    "세션을 시작하는 동안 Xbox Cloud Gaming가 서버 측 오류를 반환했습니다(PSBox 버그 아님). 잠시 후 다시 시도하거나 xbox.com/play에서 게임을 테스트해 보세요.", // XboxServerError
    "PSBox가 아닌 Xbox 서버(%s)에 의해 게임이 종료되었습니다. 다시 시작해 보세요.", // XboxGameClosedOnServer
    "로프트 멀티플레이어: 호환 가능", // LoftMultiplayerConfirmed
    "로프트 멀티플레이어: 테스트 대기 중", // LoftMultiplayerPending
    "로프트 멀티플레이어: P2에 Xbox 프로필을 요청하는 메시지가 표시됨", // LoftMultiplayerProfilePrompt
    "로프트 호환", // ModeLoftCompatible
    "계정 센터", // AccountCenter
    "Xbox 및 GeForce NOW를 연결하고 GeForce NOW 지역을 선택하여 저장한 다음 PSBox 표시 이름을 설정합니다.", // SettingDescAccountCenter
    "PSBox 클라우드 게이밍에 오신 것을 환영합니다", // OnboardingTitle
    "시작하려면 서비스를 선택하세요", // OnboardingSubtitle
    "Xbox 클라우드 연결", // OnboardingConnectXbox
    "GeForce NOW 연결", // OnboardingConnectGfn
    "계정 없이 계속하기", // OnboardingContinueOffline
    "Xbox Cloud Gaming", // XboxCloudName
    "GeForce NOW", // GeForceNowName
    "연결됨", // AccountConnected
    "연결되지 않음", // AccountDisconnected
    "오프라인(캐시됨)", // AccountOffline
    "연결하다", // ConnectAccount
    "다시 연결", // ReconnectAccount
    "연결 끊기", // DisconnectAccount
    "PSBox 표시 이름", // PsboxDisplayName
    "Xbox가 로그인되지 않은 경우 PSBox 로프트 및 상단 바에서 사용됩니다.", // PsboxDisplayNameHint
    "이름 수정", // EditDisplayName
    "GeForce NOW에 로그인", // GfnSignInTitle
    "QR 코드를 스캔하거나 아래 링크를 엽니다. NVIDIA에 로그인하고 메시지가 나타나면 코드를 입력하세요.", // GfnSignInHint
    "NVIDIA 로그인 열기", // GfnOpenBrowser
    "NVIDIA 승인을 기다리는 중...", // GfnWaitingAuth
    "GeForce NOW 대기열: 위치 %s(ETA ~%s)", // GfnQueueStatus
    "GeForce NOW 리그(위치 %s)를 기다리는 중...", // GfnQueueWaiting
    "GeForce NOW %s 세션이 %s에서 종료됩니다.", // GfnSessionLimitWarning
    "GFN 티어", // GfnTierLabel
    "서버 지역", // GfnRegionLabel
    "GFN Store광고", // GfnStoreFilterLabel
    "모든 매장", // GfnStoreAll
    "GFN 카탈로그 새로 고침", // GfnRefreshLibrary
    "모두", // ProviderFilterAll
    "GeForce NOW 세션이 만료되었습니다. 계정 센터에 다시 로그인하세요.", // GfnAuthExpired
    "지금은 GeForce NOW에 연결할 수 없습니다. 캐시된 카탈로그를 표시합니다.", // GfnOfflineCached
    "저장", // SaveLabel
    "취소", // CancelLabel
    "PSBox 표시 이름을 입력하세요.", // OskPromptDisplayName
    "계정 센터 열기", // OpenAccountCenter
    "GFN: %s", // SignedInGfnAs
    "최근에 플레이한", // RecentlyPlayed
    "GeForce NOW • 무료 플레이", // GfnShelfFreeToPlay
    "GeForce NOW • 인기", // GfnShelfPopular
    "이번 주 무료", // GfnShelfFreeThisWeek
    "Xbox Cloud Gaming 및 라이브러리에 액세스하려면 Microsoft / Xbox 계정에 로그인하세요.", // AcctDescConnectXbox
    "Xbox Cloud Gaming 서버 지역(자동 또는 특정 데이터 센터)을 선택합니다. 다음 출시부터 적용됩니다.", // AcctDescXboxRegion
    "계정에 특정 국가가 필요한 경우 Microsoft/Xbox 서비스에 로그인할 때 사용되는 지역입니다.", // AcctDescLoginCountry
    "게임 가격, 무료 청구 및 Microsoft Store 링크를 표시하는 데 사용되는 매장 국가입니다.", // AcctDescStoreCountry
    "Xbox 계정 세션, 권한 및 클라우드 스트리밍 가용성을 빠르게 확인합니다.", // AcctDescCheckSignIn
    "Xbox 계정에서 로그아웃하고 이 장치에서 캐시된 Xbox 토큰을 지웁니다.", // AcctDescDisconnectXbox
    "먼저 로그아웃하지 않고 NVIDIA GeForce NOW 세션을 연결하거나 자동으로 새로 고칩니다.", // AcctDescConnectGfn
    "GeForce NOW 서버 지역(자동 또는 특정 파트너 영역)을 선택합니다. 다음 출시부터 적용됩니다.", // AcctDescGfnRegion
    "GeForce NOW 카탈로그에 어떤 PC 매장을 표시할지 선택하고 누락된 매장 계정을 연결하세요.", // AcctDescGfnStores
    "GeForce NOW 계정에서 로그아웃하고 이 장치에서 캐시된 NVIDIA 토큰을 지웁니다.", // AcctDescDisconnectGfn
    "Xbox 게이머태그가 로그인되어 있지 않을 때 PSBox 로프트 및 상단 표시줄에 표시되는 표시 이름을 설정합니다.", // AcctDescPsboxName
    "브라우저를 여는 중...", // OpeningBrowser
    "브라우저를 자동으로 열 수 없습니다. QR 코드를 스캔하거나 코드를 복사하세요.", // BrowserOpenFailed
    "브라우저 열림 ✓", // BrowserOpenedHint
    "GeForce NOW 매장", // GfnStoresTitle
    "계정 연결", // GfnStoreLinkAccount
    "연결됨", // GfnStoreLinked
    "연결되지 않음", // GfnStoreNotLinked
    "GeForce NOW에서 스토어를 동기화하거나 이미 보유한 게임을 표시하세요.", // GfnOwnedEmptyHint
    "이미 보유함 • 실행", // GfnAlreadyOwnLaunch
    "+ 내 게임", // GfnMarkOwned
    "내 게임에 포함됨 ✓", // GfnUnmarkOwned
    "GFN 제공업체", // GfnProviderLabel
    "GeForce NOW 로그인 제공업체(자동, NVIDIA 직접 또는 ABYA·GFN Korea 등 지역 파트너)를 선택합니다. 변경하려면 다시 연결하세요.", // AcctDescGfnProvider
    "다시 동기화", // GfnStoreResync
    "연결 해제", // GfnStoreUnlink
    "해제 확인?", // GfnStoreUnlinkConfirm
    "동기화 중...", // GfnStoreSyncing
    "매장 로그인 대기 중...", // GfnStoreLinkingWait
    "카탈로그 전용", // GfnStoreCatalogOnly
    "%s개 동기화됨", // GfnStoreSyncedCount
    "%s / %s 연결됨", // GfnStoresConnectedSummary
    "모두 다시 동기화 및 새로고침", // GfnStoreResyncAll
    "QR을 스캔하거나 %s에서 코드를 입력하세요:", // GfnStoreLinkCodeHint
    "매장을 연결하려면 먼저 GeForce NOW에 로그인하세요.", // GfnStoreSignInRequired
    "취소 중...", // GfnStoreCancelling
    "카탈로그", // GfnStoreToggleCatalog
    "Game Pass • 보유 게임 • Remote Play", // OnboardingXboxSubtitle
    "Steam, Epic Games, Ubisoft, Xbox, EA, GOG, Battle.net, Gaijin 보유 게임", // OnboardingGfnSubtitle
    "서버에 연결할 수 없습니다. 인터넷 연결을 확인한 후 다시 시도하세요.", // DnsLookupFailedGeneric
    "비디오 렌더러", // SwitchRenderer
    "Framebuffer + NEON (에뮬레이터)", // SwitchRendererFramebuffer
    "deko3d (하드웨어)", // SwitchRendererDeko3d
    "Switch 그래픽 백엔드를 선택합니다: Framebuffer + NEON(Eden 등 에뮬레이터 호환) 또는 deko3d GPU(Switch 실기에서 NVTEGRA 제로 카피 및 선명도). 재시작이 필요합니다.", // SettingDescSwitchRenderer
    "컨트롤러 마우스", // MenuVirtualMouse
    "PC 런처 창(Steam, Epic 등)에서 컨트롤러를 마우스로 사용합니다. 스틱: 이동, A/RT: 클릭, B/LT: 우클릭, X: Enter, Y: Esc.", // SettingDescVirtualMouse
    "컨트롤러 마우스 켜짐 — 스틱: 이동 · A/RT: 클릭 · B/LT: 우클릭 · X: Enter · Y: Esc", // VirtualMouseOnToast
    "컨트롤러 마우스 꺼짐", // VirtualMouseOffToast
    "기다리는 동안 미니게임을 하거나 방을 꾸며보세요", // WaitInLoftSubtitle
    "Nintendo Switch: USB 마우스와 키보드가 제대로 작동하지 않을 수 있습니다. 인게임 메뉴(+ 및 -)에서 컨트롤러 마우스를 사용하세요.", // SwitchGfnKbmDisclaimer
    "GeForce NOW가 대기열 순번을 종료했습니다(서버 혼잡 또는 시간 초과). 대기열에 다시 참가해 주세요.", // GfnQueueAbandoned
    "자동 로그인만 지원", // GfnStoreLinkOnly
    "GeForce NOW는 이 스토어를 자동 동기화하지 않습니다. 각 게임 페이지에서 '+ 내 게임'으로 직접 추가하세요.", // GfnStoreSyncUnsupported
    "가상 키보드", // MenuVirtualKeyboard
    "PC 런처(Battle.net, EA, Steam 등)에서 이메일, 비밀번호 또는 2FA 코드를 입력할 수 있는 화면 키보드를 엽니다.", // SettingDescVirtualKeyboard
    "컨트롤러 마우스 속도: %s", // LauncherMouseSpeedToast
    "터치 포인터 켜짐 — 탭: 클릭 · 드래그: 이동 · 길게 누르기: 우클릭", // TouchPointerToast
    "해상도를 %s(으)로 변경하는 중...", // ResSwitchingTitle
    "해상도 %s 적용됨", // ResSwitchDoneTitle
    "서버 응답 대기 중 (~15초)...", // ResSwitchWaitingServer
    "고비트레이트로 비디오 재연결 중 (~3초)...", // ResSwitchReconnectingHq
    "비디오 스트림 조정 중...", // ResSwitchAdjusting
    "해상도 및 비트레이트 업데이트됨", // ResSwitchDoneSub
    "GeForce NOW에서 이 게임의 접근을 거부했습니다 (8A910006). 선택한 제공업체(설정 > GeForce NOW)에서 GeForce NOW 멤버십이 활성화되어 있는지, 스토어 계정(Steam, Epic, Xbox 또는 Ubisoft)이 연동·동기화되어 있는지 확인하세요.", // GfnEntitlementDenied
    "계정 또는 파트너 제공업체가 현재 제한 모드 상태여서 GeForce NOW 스트리밍이 차단되었습니다 (8A91000D). nvidia.com에서 GeForce NOW 멤버십과 계정 상태를 확인하세요.", // GfnLimitedModeDenied
    "스트림 연결이 끊어졌습니다: %s", // StreamDisconnected
    "모두 보기", // ShowAll
    "동작 줄이기", // ReduceMotion
    "빠르게 깜빡이는 경고와 강한 애니메이션(카트 경고, 커서 깜빡임 등)을 줄입니다.", // SettingDescReduceMotion
    "로프트 음악 볼륨", // LoftMusicVolume
    "게임 오디오와 별도로 PSBox 로프트 배경 음악 볼륨을 조절합니다.", // SettingDescLoftMusicVolume
    "음성 채팅 볼륨", // VoiceVolume
    "게임 오디오와 별도로 수신 음성 채팅 볼륨을 조절합니다.", // SettingDescVoiceVolume
    "다시 눌러 연결 끊기", // ConfirmDisconnect
    "게임 숨김 — R3로 실행 취소", // HiddenUndoToast
    "확인", // StreamKbOk
    "이동", // StreamKbMove
    "닫기", // StreamKbClose
    "스페이스", // StreamKbSpace
    "숨기기", // StreamKbMask
    "표시", // StreamKbShow
    "입력 미리보기", // StreamKbTypeHint
    "%s: 마우스  •  %s: 키보드", // StreamMenuGfnShortcuts
    "인터넷에 연결되어 있지 않습니다. Wi-Fi 또는 네트워크 연결을 확인한 후 다시 시도하세요.", // NoInternetConnection
    "GeForce NOW 세션을 재개하는 중...", // GfnResumingSession
    "GeForce NOW에 이전 세션이 아직 활성 상태이거나 세션 한도에 도달했습니다(4AF1201A). 몇 분 기다리거나 다른 기기의 세션을 종료한 뒤 다시 시도해 주세요.", // GfnSessionLimitExceeded
    "GeForce NOW: %s (다음 세션부터 적용)", // GfnResolutionNextSession
    "GeForce NOW는 실행 시 해상도를 설정합니다. 여기서 변경하면 다음 세션에 적용됩니다", // MenuDescGfnResolution
    "GeForce NOW 세션이 다른 기기에서 계속되었습니다.", // GfnSessionTakenOver
    "라이브러리에서 감지되지 않음 • %s에서 게임을 보유해야 함", // GfnNotOwnedNotice
    "계정에서 게임을 찾을 수 없음", // GfnUnownedLaunchTitle
    "%s이(가) 동기화된 %s 라이브러리에서 감지되지 않았습니다. GeForce NOW에서 플레이하려면 해당 스토어에서 게임을 보유하고 있어야 합니다. 동기화되지 않은 스토어 계정에 이미 보유 중인 경우에만 계속하세요.", // GfnUnownedLaunchBody
    "그래도 실행", // GfnUnownedLaunchConfirm
};
