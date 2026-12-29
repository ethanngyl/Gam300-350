/*!************************************************************************
\file LoginScreen.jsx
\author Bryan Lim Jun Jie
\par DP email: bryanjunjie.lim@digipen.edu
\par Course: csd3401f26
\par Software Engineering Project 5
\date 08-10-2026
\brief
Log in / create account screen, opened from the landing page's "Log in"
(#/login) or "Get started" (#/signup) buttons. Validates the
form shape (email format, a password, and when creating an account a name,
a password that meets PasswordRules.js - shown as a live checklist - and a
matching "Confirm password"), then posts it to the backend: /auth/signup creates the account
in the SQLite database (password stored only as a hash), /auth/login checks
the password. On success the user object the server returns is handed to
the parent, which keeps it as this browser's session.
Form problems show under the field they belong to, all at once, and each
clears as soon as that field is edited.
Email verification: when /auth/signup answers { verificationRequired: true }
the card switches to "Check your email", six boxes for the 6-character
code (letters and numbers) the server emailed; /auth/verify-email checks it
and returns the user, /auth/resend-verification sends a new one. Until the
backend sends verificationRequired, sign-up signs in straight away as before.
Layout: one centred card on a black-to-magenta gradient (LoginScreen.css,
"Centred layout"); the older left hero panel is still in the markup but hidden. The GENESIS logo goes back to the
landing page. "Continue with Google" sends the browser to /auth/google once
the backend supports it (GOOGLE_SIGN_IN_READY); until then it says so.
"Forgot password?" switches the card to two more steps: the email
(/auth/forgot-password emails a 6-digit code), then the code and a new
password (/auth/reset-password), after which the card goes back to Sign in.
**************************************************************************/

import { useEffect, useRef, useState } from 'react';
import genesisLogo from './GenesisLogo.svg';
import Icon from './Icons.jsx';
import { PASSWORD_RULES, passwordProblem } from './PasswordRules.js';
import './LoginScreen.css';

// TODO(backend): set to true once GET /auth/google starts the Google sign-in
// and redirects back to the site with the session cookie set.
const GOOGLE_SIGN_IN_READY = true;
// Relative, so no server address is written into the frontend: the VM starts
// Google sign-in itself, and other machines' backends send the browser on to
// the VM (VM_AUTH_URL in the backend's .env).
const GOOGLE_SIGN_IN_URL = '/api/v1/auth/google';

// "Forgot password?": ask for an emailed code, then use it with a new password.
const FORGOT_PASSWORD_URL = '/api/v1/auth/forgot-password';
const RESET_PASSWORD_URL = '/api/v1/auth/reset-password';
// Email verification after sign-up (see the header).
const VERIFY_EMAIL_URL = '/api/v1/auth/verify-email';
const RESEND_VERIFICATION_URL = '/api/v1/auth/resend-verification';
const VERIFY_CODE_LENGTH = 6;
// The server allows one code request per email per minute.
const RESEND_AFTER_MS = 60 * 1000;

// Posts JSON to the backend; returns { ok, data } (data is {} if the reply
// wasn't JSON, e.g. from a proxy).
async function postJson(url, body) {
    const res = await fetch(url, {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(body),
    });
    const data = await res.json().catch(() => ({}));
    return { ok: res.ok, data };
}


// Live list of the new-password rules (PasswordRules.js), each ticked green
// once the password meets it.
function PasswordChecklist({ password }) {
    return (
        <ul className="auth-password-rules">
            {PASSWORD_RULES.map((rule) => {
                const met = rule.test(password);
                return (
                    <li key={rule.id} className={met ? 'is-met' : undefined}>
                        <span className="auth-password-rule-mark" aria-hidden="true">
                            {met && <Icon name="check" size={11} />}
                        </span>
                        <span>{rule.label}</span>
                        <span className="auth-visually-hidden">{met ? ' - done' : ' - not yet'}</span>
                    </li>
                );
            })}
        </ul>
    );
}

// The problems with the sign-in / sign-up fields, keyed by field (name, email,
// password, confirm); empty when the form can be sent.
function formProblems({ isSignUp, displayName, email, password, passwordAgain }) {
    const problems = {};
    if (isSignUp && !displayName.trim()) problems.name = 'Enter your name.';
    if (!email.trim()) problems.email = 'Enter your email address.';
    else if (!/^\S+@\S+\.\S+$/.test(email.trim())) problems.email = 'Enter a valid email address, like name@example.com.';
    if (isSignUp) {
        if (!password) problems.password = 'Create a password.';
        else if (passwordProblem(password)) problems.password = 'Your password needs to meet all three rules.';
        if (!passwordAgain) problems.confirm = 'Type your password again.';
        else if (password !== passwordAgain) problems.confirm = 'Passwords don\'t match.';
    } else if (!password) {
        problems.password = 'Enter your password.';
    }
    return problems;
}

// A field's problem, under the field (linked to its input by aria-describedby).
function FieldError({ field, message }) {
    if (!message) return null;
    return <span className="auth-field-hint" id={`auth-error-${field}`}>{message}</span>;
}

// Six boxes for the emailed code: letters and numbers, shown in capitals.
// Typing moves to the next box, Backspace on an empty box goes back, and
// pasting the whole code fills every box.
function CodeBoxes({ value, onChange, disabled, hasError }) {
    const boxes = useRef([]);
    const characters = Array.from({ length: VERIFY_CODE_LENGTH }, (_, index) => value[index] ?? '');

    // The card opens ready to type (or paste) the code.
    useEffect(() => {
        boxes.current[0]?.focus();
    }, []);

    function focusBox(index) {
        boxes.current[Math.max(0, Math.min(VERIFY_CODE_LENGTH - 1, index))]?.focus();
    }

    // Writes typed or pasted text into the boxes from `index` on.
    function fillFrom(index, text) {
        const typed = text.toUpperCase().replace(/[^A-Z0-9]/g, '');
        if (!typed) return;
        const next = characters.slice();
        typed.split('').slice(0, VERIFY_CODE_LENGTH - index).forEach((character, offset) => {
            next[index + offset] = character;
        });
        onChange(next.join(''));
        focusBox(index + typed.length);
    }

    function clearBox(index) {
        const next = characters.slice();
        next[index] = '';
        onChange(next.join(''));
    }

    function handleKeyDown(event, index) {
        if (event.key === 'Backspace' && !characters[index] && index > 0) {
            event.preventDefault();
            clearBox(index - 1);
            focusBox(index - 1);
        } else if (event.key === 'ArrowLeft') {
            event.preventDefault();
            focusBox(index - 1);
        } else if (event.key === 'ArrowRight') {
            event.preventDefault();
            focusBox(index + 1);
        }
    }

    return (
        <div className={hasError ? 'auth-code is-invalid' : 'auth-code'} role="group" aria-label={`${VERIFY_CODE_LENGTH}-character code`}>
            {characters.map((character, index) => (
                <input
                    key={`box-${index}`}
                    ref={(element) => { boxes.current[index] = element; }}
                    type="text"
                    autoCapitalize="characters"
                    autoComplete={index === 0 ? 'one-time-code' : 'off'}
                    spellCheck={false}
                    value={character}
                    disabled={disabled}
                    aria-label={`Character ${index + 1} of ${VERIFY_CODE_LENGTH}`}
                    aria-invalid={hasError || undefined}
                    onChange={(event) => {
                        const text = event.target.value;
                        if (!text) clearBox(index);
                        // A filled box gets the new character typed after the old one.
                        else fillFrom(index, character && text.length > 1 ? text.slice(1) : text);
                    }}
                    onPaste={(event) => {
                        event.preventDefault();
                        fillFrom(index, event.clipboardData.getData('text'));
                    }}
                    onKeyDown={(event) => handleKeyDown(event, index)}
                    onFocus={(event) => event.target.select()}
                />
            ))}
        </div>
    );
}

// "Passwords don't match" under a confirm field, once something has been typed in it.
function MismatchHint({ password, confirmation }) {
    if (!confirmation || confirmation === password) return null;
    return <span className="auth-field-hint">Passwords don&apos;t match.</span>;
}

// Google's "G" logo, as required on a Google sign-in button.
function GoogleLogo({ size = 17 }) {
    return (
        <svg width={size} height={size} viewBox="0 0 24 24" aria-hidden="true">
            <path fill="#4285F4" d="M21.35 11.1h-9.18v3.71h5.28c-.23 1.2-.91 2.22-1.93 2.9v2.41h3.12c1.83-1.68 2.88-4.16 2.88-7.09 0-.67-.06-1.32-.17-1.93Z" />
            <path fill="#34A853" d="M12.17 21.5c2.62 0 4.82-.87 6.43-2.36l-3.12-2.41c-.87.58-1.98.92-3.31.92-2.53 0-4.67-1.71-5.44-4.01H3.51v2.49a9.7 9.7 0 0 0 8.66 5.37Z" />
            <path fill="#FBBC05" d="M6.73 13.64a5.83 5.83 0 0 1 0-3.73V7.42H3.51a9.72 9.72 0 0 0 0 8.71l3.22-2.49Z" />
            <path fill="#EA4335" d="M12.17 5.9c1.43 0 2.72.49 3.73 1.47l2.79-2.79C17 3.01 14.79 2.05 12.17 2.05a9.7 9.7 0 0 0-8.66 5.37l3.22 2.49c.77-2.3 2.91-4.01 5.44-4.01Z" />
        </svg>
    );
}

function LoginScreen({ initialMode = 'signin', onLogin, onBackToLanding }) {
    const [mode, setMode] = useState(initialMode);
    const [displayName, setDisplayName] = useState('');
    const [email, setEmail] = useState('');
    const [password, setPassword] = useState('');
    const [passwordAgain, setPasswordAgain] = useState(''); // "Confirm password" when creating an account
    const [rememberMe, setRememberMe] = useState(false);
    const [errorMessage, setErrorMessage] = useState(null);
    // A success message (code sent, password changed).
    const [notice, setNotice] = useState(null);
    const [isSubmitting, setIsSubmitting] = useState(false);
    // "Forgot password?" steps: mode 'forgot' (email) then 'reset' (code + new password).
    const [resetCode, setResetCode] = useState('');
    const [newPassword, setNewPassword] = useState('');
    const [confirmPassword, setConfirmPassword] = useState('');
    const [canResend, setCanResend] = useState(false);
    // Problems with the fields, shown under each one (see formProblems).
    const [fieldErrors, setFieldErrors] = useState({});
    // Email verification: the code typed so far.
    const [verifyCode, setVerifyCode] = useState('');

    const isSignUp = mode === 'signup';
    const isForgot = mode === 'forgot';
    const isReset = mode === 'reset';
    const isPasswordReset = isForgot || isReset;
    const isVerify = mode === 'verify';

    // "Resend code" becomes available a minute after a code was sent.
    useEffect(() => {
        if (!(isReset || isVerify) || canResend) return undefined;
        const timer = setTimeout(() => setCanResend(true), RESEND_AFTER_MS);
        return () => clearTimeout(timer);
    }, [isReset, isVerify, canResend]);

    // Changes one field and clears its problem (and the form's error).
    function editField(field, setter) {
        return (event) => {
            setter(event.target.value);
            if (fieldErrors[field]) setFieldErrors((errors) => ({ ...errors, [field]: undefined }));
            if (errorMessage) setErrorMessage(null);
        };
    }

    // Props that tie an input to its problem for screen readers.
    function invalidProps(field) {
        return {
            id: `auth-input-${field}`,
            ...(fieldErrors[field] ? { 'aria-invalid': true, 'aria-describedby': `auth-error-${field}` } : {}),
        };
    }

    // The input box's class, red when its field has a problem.
    function inputClass(field) {
        return fieldErrors[field] ? 'auth-input is-invalid' : 'auth-input';
    }

    function switchMode() {
        setMode(isSignUp ? 'signin' : 'signup');
        setErrorMessage(null);
        setNotice(null);
        setPasswordAgain('');
        setFieldErrors({});
    }

    function backToSignIn() {
        setMode('signin');
        setFieldErrors({});
        setErrorMessage(null);
        setNotice(null);
        setResetCode('');
        setNewPassword('');
        setConfirmPassword('');
    }

    // Leaves the page for Google's sign-in. The backend sends the browser back
    // to the site afterwards, where App's GET /auth/me picks up the session.
    function continueWithGoogle() {
        if (!GOOGLE_SIGN_IN_READY) {
            setErrorMessage('Google sign-in is coming soon. Please use your email for now.');
            return;
        }
        window.location.href = GOOGLE_SIGN_IN_URL;
    }

    // Step 1 of "Forgot password?": ask for the email (kept if already typed).
    function handleForgotPassword() {
        setMode('forgot');
        setErrorMessage(null);
        setNotice(null);
    }

    // Emails a code (the reply is the same whether or not the account
    // exists), then moves on to step 2. Also used by "Resend code".
    async function requestResetCode() {
        const trimmedEmail = email.trim();
        if (!/^\S+@\S+\.\S+$/.test(trimmedEmail)) {
            setErrorMessage('Enter a valid email address.');
            return;
        }
        setErrorMessage(null);
        setIsSubmitting(true);
        try {
            const { ok, data } = await postJson(FORGOT_PASSWORD_URL, { email: trimmedEmail });
            if (!ok) {
                setErrorMessage(data.error || 'Something went wrong. Please try again.');
                return;
            }
            setNotice(data.message || 'If an account exists for that email, we\'ve sent it a code.');
            setMode('reset');
            setCanResend(false);
        } catch {
            setErrorMessage('Could not reach the server. Is the backend running?');
        } finally {
            setIsSubmitting(false);
        }
    }

    // Step 2: the code from the email and the new password.
    async function submitNewPassword() {
        if (!/^\d{6}$/.test(resetCode.trim())) {
            setErrorMessage('Enter the 6-digit code from the email.');
            return;
        }
        const weakness = passwordProblem(newPassword);
        if (weakness) {
            setErrorMessage(weakness);
            return;
        }
        if (newPassword !== confirmPassword) {
            setErrorMessage('The two new passwords don\'t match.');
            return;
        }
        setErrorMessage(null);
        setIsSubmitting(true);
        try {
            const { ok, data } = await postJson(RESET_PASSWORD_URL, {
                email: email.trim(),
                code: resetCode.trim(),
                newPassword,
            });
            if (!ok) {
                setErrorMessage(data.error || 'Something went wrong. Please try again.');
                return;
            }
            // Back to Sign in, with the email still filled in.
            setMode('signin');
            setNotice(data.message || 'Password changed. Sign in with your new password.');
            setPassword('');
            setResetCode('');
            setNewPassword('');
            setConfirmPassword('');
        } catch {
            setErrorMessage('Could not reach the server. Is the backend running?');
        } finally {
            setIsSubmitting(false);
        }
    }

    // Email verification: checks the code; the server answers with the user.
    async function submitVerifyCode() {
        if (verifyCode.length !== VERIFY_CODE_LENGTH) {
            setErrorMessage(`Enter all ${VERIFY_CODE_LENGTH} characters from the email.`);
            return;
        }
        setErrorMessage(null);
        setNotice(null);
        setIsSubmitting(true);
        try {
            const { ok, data } = await postJson(VERIFY_EMAIL_URL, { email: email.trim(), code: verifyCode });
            if (!ok) {
                setErrorMessage(data.error || 'That code didn\'t work. Check the email and try again.');
                return;
            }
            onLogin(data);
        } catch {
            setErrorMessage('Could not reach the server. Is the backend running?');
        } finally {
            setIsSubmitting(false);
        }
    }

    // "Resend code" on the verification card.
    async function resendVerifyCode() {
        setErrorMessage(null);
        setIsSubmitting(true);
        try {
            const { ok, data } = await postJson(RESEND_VERIFICATION_URL, { email: email.trim() });
            if (!ok) {
                setErrorMessage(data.error || 'Something went wrong. Please try again.');
                return;
            }
            setNotice(`We sent a new code to ${email.trim()}.`);
            setVerifyCode('');
            setCanResend(false);
        } catch {
            setErrorMessage('Could not reach the server. Is the backend running?');
        } finally {
            setIsSubmitting(false);
        }
    }

    // "Use a different email": back to the sign-up form, details kept.
    function backToSignUp() {
        setMode('signup');
        setErrorMessage(null);
        setNotice(null);
        setVerifyCode('');
    }


    async function handleSubmit(event) {
        event.preventDefault();
        if (isForgot || isReset) {
            if (isForgot) await requestResetCode();
            else await submitNewPassword();
            return;
        }
        if (isVerify) {
            await submitVerifyCode();
            return;
        }

        const trimmedEmail = email.trim();
        // Every problem at once, each under its field. New accounts must meet
        // every password rule; signing in only needs a password, so accounts
        // made before the rules existed can still log in.
        const problems = formProblems({ isSignUp, displayName, email, password, passwordAgain });
        setFieldErrors(problems);
        if (Object.keys(problems).length > 0) {
            setErrorMessage(null);
            const firstField = ['name', 'email', 'password', 'confirm'].find((field) => problems[field]);
            document.getElementById(`auth-input-${firstField}`)?.focus();
            return;
        }

        setErrorMessage(null);
        setNotice(null);
        setIsSubmitting(true);

        try {
            const body = isSignUp
                // No "Keep me logged in" when creating an account: the new session ends with the browser.
                ? { name: displayName.trim(), email: trimmedEmail, password }
                : { email: trimmedEmail, password, remember: rememberMe };
            const res = await fetch(isSignUp ? '/api/v1/auth/signup' : '/api/v1/auth/login', {
                method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: JSON.stringify(body),
            });
            // The backend always answers JSON; fall back to {} if a proxy
            // or crash returned something else.
            const data = await res.json().catch(() => ({}));

            if (!res.ok) {
                setErrorMessage(data.error || 'Something went wrong. Please try again.');
                return;
            }
            // The server emailed a code first: ask for it before signing in.
            if (isSignUp && data.verificationRequired) {
                setMode('verify');
                setVerifyCode('');
                setCanResend(false);
                return;
            }
            onLogin(data);
        } catch {
            setErrorMessage('Could not reach the server. Is the backend running?');
        } finally {
            setIsSubmitting(false);
        }
    }

    const logo = (
        <button
            type="button"
            className="auth-logo"
            onClick={() => {
                onBackToLanding();
            }}
            aria-label="Back to the GENESIS home page"
        >
            <span className="auth-logo-mark"><img src={genesisLogo} alt="" /></span>
            GENESIS
        </button>
    );

    return (
        <div className="auth-page">
            <aside className="auth-hero">
                {logo}
                <div className="auth-hero-copy">
                    <h2>Build 3D models from photos.</h2>
                    <p>
                        Upload photos or a walkaround video of an object. Genesis rebuilds it
                        as a 3D model you can edit and share.
                    </p>
                    <button type="button" className="forma-btn auth-alternative auth-hero-back" onClick={onBackToLanding}>
                        <Icon name="arrowLeft" size={17} /> Genesis Home
                    </button>
                </div>
            </aside>

            <main className="auth-panel">
                <form className={`auth-card${mode === 'signin' ? ' is-login' : ''}${isSignUp ? ' is-signup' : ''}`} onSubmit={handleSubmit} noValidate>
                    <div className="auth-card-logo">{logo}</div>
                    {/* Phones: the hero is hidden, so logging in opens with its line instead. */}
                    {mode === 'signin' && (
                        <div className="auth-card-intro" aria-hidden="true">
                            <p className="auth-card-intro-title">Build 3D models from photos.</p>
                            <p>Upload photos or a walkaround video of an object. Genesis rebuilds it as a 3D model you can edit and share.</p>
                        </div>
                    )}
                    <p className="auth-eyebrow">
                        {isSignUp ? 'Get started' : isPasswordReset ? 'Forgot password' : 'Welcome back'}
                    </p>
                    <h1>
                        {isVerify ? 'Check your email'
                            : isSignUp ? 'Create your Genesis account'
                            : isForgot ? 'Reset your password'
                                : isReset ? 'Enter your code'
                                    : 'Log in to Genesis'}
                    </h1>
                    {isVerify && (
                        <>
                            <p className="auth-note">
                                Enter the {VERIFY_CODE_LENGTH}-character code we sent to <strong>{email.trim()}</strong>.
                            </p>
                            <CodeBoxes
                                value={verifyCode}
                                onChange={(code) => {
                                    setVerifyCode(code);
                                    if (errorMessage) setErrorMessage(null);
                                }}
                                disabled={isSubmitting}
                                hasError={Boolean(errorMessage)}
                            />
                        </>
                    )}
                    {isForgot && (
                        <p className="auth-note">
                            Enter your account&apos;s email and we&apos;ll send you a 6-digit code to set a new password.
                        </p>
                    )}

                    {isSignUp && (
                        <label className="auth-field">
                            <span className="auth-field-label">Name</span>
                            <span className={inputClass('name')}>
                                <Icon name="user" size={16} />
                                <input
                                    {...invalidProps('name')}
                                    type="text"
                                    value={displayName}
                                    onChange={editField('name', setDisplayName)}
                                    autoComplete="name"
                                    placeholder="Your name"
                                />
                            </span>
                            <FieldError field="name" message={fieldErrors.name} />
                        </label>
                    )}

                    {!isVerify && (
                        <label className="auth-field">
                            <span className="auth-field-label">Email address</span>
                            <span className={inputClass('email')}>
                                <Icon name="mail" size={16} />
                                <input
                                    {...invalidProps('email')}
                                    type="email"
                                    value={email}
                                    onChange={editField('email', setEmail)}
                                    autoComplete="email"
                                    placeholder="name@example.com"
                                />
                            </span>
                            <FieldError field="email" message={fieldErrors.email} />
                        </label>
                    )}

                    {isReset && (
                        <>
                            <label className="auth-field">
                                <span className="auth-field-label">6-digit code</span>
                                <span className="auth-input">
                                    <Icon name="mail" size={16} />
                                    <input
                                        type="text"
                                        inputMode="numeric"
                                        maxLength={6}
                                        value={resetCode}
                                        onChange={(event) => setResetCode(event.target.value.replace(/\D/g, ''))}
                                        autoComplete="one-time-code"
                                        placeholder="123456"
                                    />
                                </span>
                            </label>
                            <label className="auth-field">
                                <span className="auth-field-label">New password</span>
                                <span className="auth-input">
                                    <Icon name="lock" size={16} />
                                    <input
                                        type="password"
                                        value={newPassword}
                                        onChange={(event) => setNewPassword(event.target.value)}
                                        autoComplete="new-password"
                                        placeholder="Create a new password"
                                    />
                                </span>
                            </label>
                            <PasswordChecklist password={newPassword} />
                            <label className="auth-field">
                                <span className="auth-field-label">Confirm new password</span>
                                <span className="auth-input">
                                    <Icon name="lock" size={16} />
                                    <input
                                        type="password"
                                        value={confirmPassword}
                                        onChange={(event) => setConfirmPassword(event.target.value)}
                                        autoComplete="new-password"
                                        placeholder="Type it again"
                                    />
                                </span>
                                <MismatchHint password={newPassword} confirmation={confirmPassword} />
                            </label>
                        </>
                    )}

                    {!isPasswordReset && !isVerify && (
                        <>
                            <label className="auth-field">
                                <span className="auth-field-label">Password</span>
                                <span className={inputClass('password')}>
                                    <Icon name="lock" size={16} />
                                    <input
                                        {...invalidProps('password')}
                                        type="password"
                                        value={password}
                                        onChange={editField('password', setPassword)}
                                        autoComplete={isSignUp ? 'new-password' : 'current-password'}
                                        placeholder={isSignUp ? 'Create a password' : 'Enter your password'}
                                    />
                                </span>
                                <FieldError field="password" message={fieldErrors.password} />
                            </label>
                            {/* The rules appear once a password is being typed (or is wrong), so the
                                empty form stays short. */}
                            {isSignUp && (password || fieldErrors.password) && <PasswordChecklist password={password} />}
                            {isSignUp && (
                                <label className="auth-field">
                                    <span className="auth-field-label">Confirm password</span>
                                    <span className={inputClass('confirm')}>
                                        <Icon name="lock" size={16} />
                                        <input
                                            {...invalidProps('confirm')}
                                            type="password"
                                            value={passwordAgain}
                                            onChange={editField('confirm', setPasswordAgain)}
                                            autoComplete="new-password"
                                            placeholder="Type it again"
                                        />
                                    </span>
                                    {fieldErrors.confirm
                                        ? <FieldError field="confirm" message={fieldErrors.confirm} />
                                        : <MismatchHint password={password} confirmation={passwordAgain} />}
                                </label>
                            )}
                            {!isSignUp && (
                                <button type="button" className="auth-link auth-forgot" onClick={handleForgotPassword}>
                                    Forgot password?
                                </button>
                            )}

                            {!isSignUp && (
                                <label className="auth-remember">
                                    <input
                                        type="checkbox"
                                        checked={rememberMe}
                                        onChange={(event) => setRememberMe(event.target.checked)}
                                    />
                                    Keep me logged in
                                </label>
                            )}
                        </>
                    )}

                    {notice && <p className="auth-notice" role="status">{notice}</p>}
                    {errorMessage && <p className="auth-error" role="alert">{errorMessage}</p>}

                    <button type="submit" className="forma-btn forma-btn-primary auth-submit" disabled={isSubmitting}>
                        {isSubmitting ? 'Please wait\u2026'
                            : isVerify ? 'Verify email'
                            : isSignUp ? 'Create account'
                                : isForgot ? 'Send code'
                                    : isReset ? 'Change password'
                                        : 'Log in'}
                    </button>

                    {isPasswordReset && (
                        <div className="auth-reset-links">
                            {isReset && (
                                <button
                                    type="button"
                                    className="auth-link"
                                    onClick={() => { requestResetCode(); }}
                                    disabled={!canResend || isSubmitting}
                                    title={canResend ? 'Email a new code' : 'You can ask for a new code a minute after the last one'}
                                >
                                    Resend code
                                </button>
                            )}
                            <button type="button" className="auth-link" onClick={backToSignIn}>
                                Back to log in
                            </button>
                        </div>
                    )}

                    {isVerify && (
                        <div className="auth-reset-links">
                            <button
                                type="button"
                                className="auth-link"
                                onClick={() => { resendVerifyCode(); }}
                                disabled={!canResend || isSubmitting}
                                title={canResend ? 'Email a new code' : 'You can ask for a new code a minute after the last one'}
                            >
                                Resend code
                            </button>
                            <button type="button" className="auth-link" onClick={backToSignUp}>
                                Use a different email
                            </button>
                        </div>
                    )}

                    {!isPasswordReset && !isVerify && (
                        <>
                            <div className="auth-divider"><span>or continue with</span></div>

                            <div className="auth-alternatives">
                                <button type="button" className="forma-btn auth-alternative" onClick={continueWithGoogle} disabled={isSubmitting}>
                                    <GoogleLogo /> Google
                                </button>
                            </div>

                            <p className="auth-switch">
                                {isSignUp ? 'Already have an account?' : 'New to Genesis?'}
                                <button type="button" className="auth-link" onClick={switchMode}>
                                    {isSignUp ? 'Log in' : 'Create an account'}
                                </button>
                            </p>
                        </>
                    )}
                </form>
            </main>
        </div>
    );
}

export default LoginScreen;