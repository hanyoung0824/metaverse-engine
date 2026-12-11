import {
    AuthClient,
    AuthError,
    AuthProvider,
    DisconnectReason,
    EngineClient,
    LoginResult,
    renderGoogleButton,
    SetNicknameResult,
    type AuthAccount,
    type AuthErrorCode,
} from '@metaverse/client';

import cartridge from '@cartridge';

// 엔진 웹 페이지: 접속, 로그인(게스트, 구글, 계정 연동), 닉네임, 환영 인사. 입장한 뒤의 게임 화면은 카트리지(@cartridge)가 그림
// 게임 서버는 같은 주소의 /ws로 접속함. 개발 서버(vite.config.ts)와 스테이징 웹 서버(deploy/staging/Caddyfile)가
// /ws를 게임 서버로, /auth를 로그인 API 서버로 넘겨 줌
const serverUrl = __SERVER_URL__ || `${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.host}/ws`;
const googleClientId = __GOOGLE_CLIENT_ID__;
// 이 페이지가 붙는 서비스. 로그인 API 서버가 이 서비스용 입장권을 줌
const serviceName = __SERVICE_NAME__;

function element<T extends HTMLElement>(id: string): T {
    return document.getElementById(id) as T;
}

const status = element('status');
const savedSection = element('saved');
const savedAccount = element('saved-account');
const guestOptions = element('guest-options');
const linkStart = element('link-start');
const linkOptions = element('link-options');
const switchAccount = element('switch-account');
const loginSection = element('login');
const replaceSection = element('replace');
const nicknameForm = element<HTMLFormElement>('nickname');
const nicknameInput = element<HTMLInputElement>('nickname-input');
const nicknameError = element('nickname-error');
const lobby = element('lobby');
const welcome = element('welcome');
const game = element('game');

document.title = cartridge.title;
element('title').textContent = cartridge.title;

type Screen = 'connecting' | 'saved' | 'login' | 'replace' | 'nickname' | 'lobby';

function show(screen: Screen): void {
    savedSection.hidden = screen !== 'saved';
    replaceSection.hidden = screen !== 'replace';
    loginSection.hidden = screen !== 'login';
    nicknameForm.hidden = screen !== 'nickname';
    lobby.hidden = screen !== 'lobby';
}

const authMessages: Partial<Record<AuthErrorCode, string>> = {
    NotLoggedIn: '로그인이 풀렸어요. 다시 로그인해 주세요.',
    InvalidCredential: '구글 로그인 정보가 맞지 않아요.',
    NotGuest: '이미 연동한 계정이에요.',
    AccountInUse: '그 구글 계정으로 이미 만든 계정이 있어요.',
    GuestLoginDisabled: '이 서버는 게스트로 들어올 수 없어요. 구글 계정과 연동하면 이 계정으로 들어올 수 있어요.',
    UnknownService: '로그인 서버가 이 게임을 몰라요. 관리자에게 알려 주세요.',
    NetworkError: '로그인 서버에 접속하지 못했어요.',
};

const loginMessages: Record<LoginResult, string> = {
    [LoginResult.Ok]: '',
    [LoginResult.InvalidTicket]: '입장하지 못했어요. 다시 해 주세요.',
    [LoginResult.AlreadyLoggedIn]: '이미 로그인했어요.',
    [LoginResult.AccountInUse]: '이 계정은 다른 곳에서 접속 중이에요.',
    [LoginResult.Unavailable]: '지금은 들어갈 수 없어요. 잠시 뒤 다시 해 주세요.',
};

const nicknameMessages: Record<SetNicknameResult, string> = {
    [SetNicknameResult.Ok]: '',
    [SetNicknameResult.InvalidNickname]: '1~12글자, 앞뒤 공백 없이 정해 주세요.',
    [SetNicknameResult.NicknameTaken]: '이미 쓰는 닉네임이에요.',
    [SetNicknameResult.NotLoggedIn]: '로그인이 풀렸어요. 다시 로그인해 주세요.',
    [SetNicknameResult.AlreadySet]: '닉네임은 이미 정했어요.',
    [SetNicknameResult.Unavailable]: '지금은 정할 수 없어요. 잠시 뒤 다시 해 주세요.',
};

// 로그인은 로그인 API 서버가 쿠키로 기억함. 이 페이지는 로그인 토큰을 보지도 저장하지도 않음
const auth = new AuthClient();
const client = new EngineClient({ url: serverUrl, contentProtocolVersion: cartridge.contentProtocolVersion });
// 이 페이지에서 한 번 들어갔으면, 재접속해 세션이 없을 때 묻지 않고 다시 들어감
let playing = false;

// 입장하면 게임 화면(#game)이 창 전체를 덮음. 연결 안내(#status)만 그 위에 겹쳐 보임
function setPlaying(value: boolean): void {
    playing = value;
    document.body.classList.toggle('playing', value);
}

client.onEntered = (user) => {
    setPlaying(true);
    welcome.textContent = `${user.nickname}님 환영합니다`;
    show('lobby');
    // 게임 화면은 카트리지가 새로 그림
    game.replaceChildren();
    Promise.resolve(cartridge.enter({ client, user, root: game })).catch(showError);
};

// 재접속했지만 세션이 끝났음. 놀던 중이면 새 입장권으로 다시 들어가고, 아니면 계정 화면으로 돌아감
client.onLoggedOut = () => {
    if (client.connection.isConnected) {
        startLogin().catch(showError);
    }
};

client.onConnected = () => {
    status.textContent = '';

    // 세션이 있으면 재접속한 뒤 Resume으로 이어 감(이어지지 않으면 onLoggedOut).
    // 세션 없이 다시 붙었으면(로그인 전에 끊겼던 연결) 놀던 중일 때만 다시 들어감
    if (!client.connection.hasSession && playing) {
        enter().catch(showError);
    }
};

client.onDisconnected = (info) => {
    // 다른 곳에서 이 계정으로 들어오며 이 세션을 끝냄. 게임 화면을 치우고 계정 화면으로 돌아감
    if (info.reason === DisconnectReason.Kicked) {
        setPlaying(false);
        game.replaceChildren();
        startLogin()
            .then(() => {
                status.textContent = '다른 곳에서 이 계정으로 들어와 연결이 끊겼어요.';
            })
            .catch(showError);
        return;
    }

    if (info.reason === DisconnectReason.VersionMismatch) {
        status.textContent = '클라이언트 버전이 서버와 달라요. 새로고침해 주세요.';
    } else {
        status.textContent = info.willReconnect ? '연결이 끊겨 다시 접속하는 중…' : '서버와 연결이 끊겼어요.';
    }
};

function showError(error: unknown): void {
    if (error instanceof AuthError) {
        status.textContent = authMessages[error.code] ?? '지금은 로그인할 수 없어요. 잠시 뒤 다시 해 주세요.';
    } else {
        status.textContent = error instanceof Error ? error.message : String(error);
    }
}

// 로그인해 둔 계정이 있으면 그 계정을 보여 주고, 없으면 로그인 방법을 고르게 함
// 이 단계에서는 게임 서버에 접속하지 않음. 로그인 API 서버의 쿠키만 확인함
async function startLogin(): Promise<void> {
    status.textContent = '';
    const account = await auth.me();

    if (account && playing) {
        await enter();
    } else if (account) {
        showSaved(account);
    } else {
        show('login');
    }
}

function showSaved(account: AuthAccount): void {
    // 닉네임은 게임(서비스)마다 달라 게임 서버에 들어간 뒤에 알 수 있음
    const isGuest = account.provider === AuthProvider.Guest;
    savedAccount.textContent = isGuest ? '게스트 계정' : '구글 계정';
    guestOptions.hidden = !isGuest || !googleClientId;
    linkOptions.hidden = true;
    linkStart.hidden = false;
    switchAccount.hidden = isGuest;
    show('saved');
}

// 게임 서버에 아직 접속하지 않았으면 처음 접속함. 접속한 뒤 끊긴 연결은 Connection이 알아서 다시 붙음
async function connectToServer(): Promise<void> {
    if (client.connection.isConnected) {
        return;
    }

    if (!client.connection.canConnect) {
        throw new Error('게임 서버에 다시 접속하는 중이에요. 잠시 뒤 다시 해 주세요.');
    }

    status.textContent = '게임 서버에 접속하는 중…';

    try {
        await client.connect();
    } catch {
        throw new Error(`게임 서버(${serverUrl})에 접속하지 못했어요.`);
    }

    status.textContent = '';
}

// 로그인 API 서버에서 입장권을 받은 뒤 게임 서버에 접속해 들어감. 닉네임이 없으면 정하는 화면으로, 있으면 onEntered가 환영함
// replaceExisting이면 같은 계정으로 이미 접속해 있는 세션을 끝내고 들어감
async function enter(replaceExisting = false): Promise<void> {
    let ticket: string;

    try {
        ticket = await auth.ticket(serviceName);
    } catch (error) {
        // 로그인 API 서버가 이 쿠키를 모름(로그아웃했거나 DB를 비움). 처음처럼 로그인하게 함
        if (error instanceof AuthError && error.code === 'NotLoggedIn') {
            show('login');
        }

        throw error;
    }

    await connectToServer();
    const login = await client.loginWithTicket(ticket, { replaceExisting });

    // 들어가지 못했으면 연결을 바로 닫음. 서버의 로그인 제한 시간(loginTimeout)까지 붙잡고 있을 이유가 없음
    // 닫으면 onDisconnected가 안내를 바꾸므로 닫은 뒤에 이유를 보여 줌. 다시 누르면 새로 접속함
    if (login.result !== LoginResult.Ok) {
        client.close();

        // 같은 계정이 이미 접속해 있으면 그 접속을 끊고 들어갈지 물음. 입장권은 이미 썼으므로 '예'를 누르면 새로 받음
        if (login.result === LoginResult.AccountInUse && !replaceExisting) {
            status.textContent = '';
            show('replace');
            return;
        }

        status.textContent = loginMessages[login.result];
        return;
    }

    if (!login.nickname) {
        nicknameError.textContent = '';
        show('nickname');
        nicknameInput.focus();
    }
}

element('continue').addEventListener('click', () => {
    enter().catch(showError);
});

linkStart.addEventListener('click', () => {
    linkStart.hidden = true;
    linkOptions.hidden = false;
});

element('link-cancel').addEventListener('click', () => {
    linkStart.hidden = false;
    linkOptions.hidden = true;
});

switchAccount.addEventListener('click', () => {
    auth.logout()
        .then(() => show('login'))
        .catch(showError);
});

element('replace-yes').addEventListener('click', () => {
    enter(true).catch(showError);
});

element('replace-no').addEventListener('click', () => {
    startLogin().catch(showError);
});

element('guest-login').addEventListener('click', () => {
    auth.loginAsGuest()
        .then(() => enter())
        .catch(showError);
});

nicknameForm.addEventListener('submit', (event) => {
    event.preventDefault();
    client
        .setNickname(nicknameInput.value.trim())
        .then((result) => {
            nicknameError.textContent = nicknameMessages[result.result];
        })
        .catch(showError);
});

// 게스트 계정을 구글 계정과 연동하고 들어감. 연동하지 못하면 이유를 보여 주고 이 화면에 남음
async function linkAndEnter(idToken: string): Promise<void> {
    await auth.linkGoogle(idToken);
    await enter();
    status.textContent = '구글 계정과 연동했어요. 다른 기기에서도 구글로 로그인하면 이 계정으로 들어와요.';
}

async function setUpGoogle(): Promise<void> {
    if (!googleClientId) {
        return;
    }

    // 버튼은 둘이지만 구글 콜백은 페이지에 하나라, 보이는 화면을 보고 로그인할지 연동할지 정함
    const onIdToken = (idToken: string) => {
        const task = savedSection.hidden ? auth.loginWithGoogle(idToken).then(() => enter()) : linkAndEnter(idToken);
        task.catch(showError);
    };

    await renderGoogleButton(element('google-login'), googleClientId, onIdToken, { locale: 'ko' });
    await renderGoogleButton(element('link-google-button'), googleClientId, onIdToken, {
        locale: 'ko',
        text: 'continue_with',
    });
}

// 탭을 닫거나 새로고침할 때 Logout을 보냄. 보내지 않으면 서버가 재접속을 기다리는 동안(기본 30초) 같은 계정으로 다시 들어오지 못함
window.addEventListener('pagehide', () => client.close());

// 서버가 게스트를 받지 않으면 게스트 버튼을 숨김. 알 수 없으면 그대로 둠(누르면 서버가 이유를 알려 줌)
auth.options()
    .then((options) => {
        element('guest-login').hidden = !options.guest;
    })
    .catch(() => {});

// 처음에는 로그인 API 서버로 로그인 상태만 확인함. 게임 서버 접속은 enter()에서 입장권을 받은 뒤에 함
show('connecting');
setUpGoogle().catch((error) => console.error('Google sign-in is unavailable', error));
startLogin().catch(showError);
