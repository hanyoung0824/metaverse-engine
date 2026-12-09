// 구글 ID 토큰(JWT) 검증. 서명(구글 공개 키), 발급자, 대상(client ID), 만료를 확인함
// 공개 키는 google-auth-library가 받아 캐시함

import { OAuth2Client } from 'google-auth-library';

export type SocialVerification =
    | { status: 'Valid'; subject: string }
    | { status: 'Invalid'; reason: string }
    // 공개 키를 받지 못함
    | { status: 'Unavailable'; reason: string };

export type SocialVerifier = (credential: string) => Promise<SocialVerification>;

export function makeGoogleVerifier(clientId: string): SocialVerifier {
    const client = new OAuth2Client();

    return async (idToken) => {
        // 키를 받지 못한 것과 토큰이 틀린 것을 나눔
        try {
            await client.getFederatedSignonCertsAsync();
        } catch (error) {
            return { status: 'Unavailable', reason: String(error) };
        }

        try {
            const ticket = await client.verifyIdToken({ idToken, audience: clientId });
            const subject = ticket.getPayload()?.sub;
            return subject ? { status: 'Valid', subject } : { status: 'Invalid', reason: 'no sub' };
        } catch (error) {
            return { status: 'Invalid', reason: error instanceof Error ? error.message : String(error) };
        }
    };
}
