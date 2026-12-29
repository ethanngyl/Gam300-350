/*!************************************************************************
\file LandingScreen.jsx
\author Bryan Lim Jun Jie
\par DP email: bryanjunjie.lim@digipen.edu
\par Course: csd3401f26
\par Software Engineering Project 5
\date 25-11-2026
\brief
The landing page signed-out visitors see first, laid out like the Figma's
"Landing page - Glass". Top to bottom:
- a floating glass bar: the logo, Product, Models, How it works, Plans,
  Log in and Get started;
- the headline on black, with a model render behind three glass cards
  (a finished model, one ready for a scene, one still building), and a
  "Free plan" note beside the buttons;
- a light panel: photos in, points, a model out (the fox sample set), then
  the six things you can do in the workspace, beside a screenshot of the
  Media Library with a model's source photos over it;
- a dark panel: a gallery of models built in Genesis;
- a dark panel: the three steps from photos to a model, each on a card
  with a piece of the app it happens in (adding photos, the build's
  progress, the finished model's menu);
- a light panel: Plans (plans.js), with a Monthly / Annual switch;
- a dark panel: the closing call to action;
- the footer.
"Log in" and "Get started" both open the login screen, which links to
create-account. The pictures are our own (landing/): screenshots of the real app,
renders of the cat statue and fox sample models (engine/assets/samples), and
five of the fox photos from "Sample Image Set". The panels keep their own
light and dark colours in both themes, as in the design.
- LandingScreen({ onLogIn })
React component.
**************************************************************************/

import { useState } from 'react';
import Icon from './Icons.jsx';
import genesisLogo from './GenesisLogo.svg';
import { PLANS } from './plans.js';
import mediaLibraryScreenshot from './landing/app-media-library.webp';
import catFrontImage from './landing/cat-front.webp';
import catSideImage from './landing/cat-side.webp';
import catTurnedImage from './landing/cat-turned.webp';
import foxModelImage from './landing/fox-model.webp';
import foxPointsImage from './landing/fox-points.webp';
import foxPhoto1 from './landing/fox-photo-1.webp';
import foxPhoto2 from './landing/fox-photo-2.webp';
import foxPhoto3 from './landing/fox-photo-3.webp';
import foxPhoto4 from './landing/fox-photo-4.webp';
import foxPhoto5 from './landing/fox-photo-5.webp';
import './LandingScreen.css';

const NAV_LINKS = [
    { id: 'product', label: 'Product' },
    { id: 'models', label: 'Models' },
    { id: 'how-it-works', label: 'How it works' },
    { id: 'plans', label: 'Plans' },
];

// The glass cards over the hero's render. progress: how far a build is (0-1).
const HERO_CARDS = [
    { name: 'Cat statue', detail: 'Built from 48 photos', image: catFrontImage },
    { name: 'Cat statue side scan', detail: 'Ready to place in a scene', image: catSideImage },
    { name: 'Cat statue (turned)', detail: 'Building model', image: catTurnedImage, progress: 0.53 },
];

// Five of the 50 fox photos in "Sample Image Set", shown as small thumbnails.
const FOX_PHOTOS = [foxPhoto1, foxPhoto2, foxPhoto3, foxPhoto4, foxPhoto5];
const FOX_PHOTO_COUNT = 50;

// Photos in, a model out: the fox sample from its photos to the model.
const PIPELINE = [
    {
        title: `${FOX_PHOTO_COUNT} photos`,
        text: 'Shot on a phone, working round the fox from every side.',
    },
    {
        title: 'Cameras aligned',
        text: 'Genesis works out where each photo was taken and places the first points.',
        image: foxPointsImage,
        alt: 'Sparse coloured points in the shape of the fox',
    },
    {
        title: 'A 3D model',
        text: 'True colour, ready to turn, clean up and drop into a scene.',
        image: foxModelImage,
        alt: 'The finished fox model',
    },
];

// The models gallery. The first one is shown large.
const GALLERY = [
    { name: 'Cat statue', detail: 'Sample model', image: catFrontImage },
    { name: 'Fox', detail: 'From the sample photo set', image: foxModelImage },
    { name: 'Cat statue side scan', detail: 'Sample model', image: catSideImage },
];

const FEATURES = [
    { title: 'Add photos', text: 'Drop in an overlapping set from any camera.' },
    { title: 'Frames from video', text: 'Pull sharp, overlapping frames from a walkaround.' },
    { title: 'Photo editor', text: 'Blurry and duplicate shots are flagged before you build.' },
    { title: 'Media library', text: 'Source photos stay linked to the model they built.' },
    { title: 'Scene builder', text: 'Arrange models, set the light and the camera.' },
    { title: 'Export a model', text: 'Download it as a .ply or .obj file for other 3D tools.' },
];

// The build progress shown over the Media Library screenshot.
const BUILD_STEPS = [
    { label: 'Photos checked', value: `${FOX_PHOTO_COUNT} / ${FOX_PHOTO_COUNT}`, state: 'is-done' },
    { label: 'Cameras aligned', value: `${FOX_PHOTO_COUNT} / ${FOX_PHOTO_COUNT}`, state: 'is-done' },
    { label: 'Building model', value: '58%', state: 'is-active', progress: 0.58 },
    { label: 'Ready to view', value: '\u2013', state: 'is-pending' },
];

const STEPS = [
    {
        title: 'You shoot the object',
        text: 'Send in at least 8 photographs from different angles to render your ideal model.',
    },
    {
        title: 'Genesis does the maths',
        text: 'Every shot is aligned in 3D, then rebuilt as a model in the cloud.',
    },
    {
        title: 'You get a real model',
        text: 'View it, clean it up, drop it into a scene or export it.',
    },
];

// The finished model's menu on the third step's card.
const READY_ACTIONS = ['Open in viewer', 'Add to a scene', 'Export'];

// The picture at the top of each plan's card.
const PLAN_IMAGES = { free: catTurnedImage, pro: catFrontImage, max: catSideImage };

// A step's number, title and line, under its card.
function StepText({ index }) {
    const step = STEPS[index];
    return (
        <div className="landing-step-text">
            <span className="landing-step-number">{String(index + 1).padStart(2, '0')}</span>
            <span>
                <h3>{step.title}</h3>
                <p>{step.text}</p>
            </span>
        </div>
    );
}

function scrollToSection(sectionId) {
    document.getElementById(sectionId)?.scrollIntoView({ behavior: 'smooth', block: 'start' });
}

// A pill button with a round arrow badge on its right, as in the design.
// tone: 'pink' or 'dark'.
function PillButton({ tone = 'pink', isWide = false, onClick, children }) {
    return (
        <button
            type="button"
            className={`landing-pill is-${tone}${isWide ? ' is-wide' : ''}`}
            onClick={onClick}
        >
            <span>{children}</span>
            <span className="landing-pill-badge" aria-hidden="true">
                {/* An arrow up over a short line, as in the design. */}
                <svg width="14" height="14" viewBox="0 0 14 14" fill="none" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" strokeLinejoin="round">
                    <path d="M7 10V2.5M3.8 5.7 7 2.5l3.2 3.2M3 12.2h8" />
                </svg>
            </span>
        </button>
    );
}

function LandingScreen({ onLogIn }) {
    const [billing, setBilling] = useState('monthly');

    function logIn() {
        onLogIn();
    }

    // "Get started" opens the login screen too; it links to create-account
    // for new visitors.
    function getStarted() {
        onLogIn();
    }

    const logo = (
        <span className="landing-logo">
            <img src={genesisLogo} alt="" />
            GENESIS
        </span>
    );

    return (
        <div className="landing-page">
            <header className="landing-nav">
                {logo}
                <nav className="landing-nav-links" aria-label="Sections">
                    {NAV_LINKS.map((link) => (
                        <button key={link.id} type="button" onClick={() => scrollToSection(link.id)}>
                            {link.label}
                        </button>
                    ))}
                    <button type="button" onClick={logIn}>Log in</button>
                </nav>
                <PillButton onClick={getStarted}>Get started</PillButton>
            </header>

            <main>
                <section className="landing-container landing-hero">
                    <div className="landing-hero-copy">
                        <h1>Build 3D<br />models from<br />photos.</h1>
                        <p>
                            Upload 40 to 80 photos of an object, or a walkaround video. Genesis turns them
                            into a 3D model you can edit, stage and export in your browser.
                        </p>
                        <div className="landing-actions">
                            <PillButton onClick={getStarted}>Get started free</PillButton>
                            <button type="button" className="landing-pill is-outline" onClick={logIn}>Log in</button>
                            <span className="landing-free-note">Free plan, no card needed.</span>
                        </div>
                    </div>

                    <div className="landing-hero-visual" aria-hidden="true">
                        <img className="landing-hero-render" src={catFrontImage} alt="" />
                        <ul className="landing-hero-cards">
                            {HERO_CARDS.map((card) => (
                                <li key={card.name} className="landing-glass landing-hero-card">
                                    <img src={card.image} alt="" />
                                    <span>
                                        <strong>{card.name}</strong>
                                        <small>{card.detail}</small>
                                        {card.progress !== undefined && (
                                            <span className="landing-bar">
                                                <span style={{ width: `${card.progress * 100}%` }} />
                                            </span>
                                        )}
                                    </span>
                                </li>
                            ))}
                        </ul>
                    </div>
                </section>

                <section className="landing-panel is-light" id="product">
                    <div className="landing-container landing-pipeline">
                        <div className="landing-section-head">
                            <h2>Your photos in, a model out.</h2>
                            <p className="landing-lead">
                                Genesis places millions of coloured points where your photos agree, so the
                                model keeps the real colour and texture.
                            </p>
                        </div>
                        <ol className="landing-strip">
                            {PIPELINE.map((stage, index) => (
                                <li key={stage.title}>
                                    {index === 0 ? (
                                        <div className="landing-strip-panel is-fan" aria-hidden="true">
                                            {FOX_PHOTOS.map((photo) => (
                                                <img key={photo} src={photo} alt="" loading="lazy" />
                                            ))}
                                        </div>
                                    ) : (
                                        <div className="landing-strip-panel">
                                            <img src={stage.image} alt={stage.alt} loading="lazy" />
                                        </div>
                                    )}
                                    <h3>{stage.title}</h3>
                                    <p>{stage.text}</p>
                                </li>
                            ))}
                        </ol>
                    </div>

                    <div className="landing-container landing-split">
                        <div className="landing-split-copy">
                            <h2>Check, build, stage and export in one workspace.</h2>
                            <p className="landing-lead">These are the screens you use once you log in.</p>
                            <ul className="landing-features">
                                {FEATURES.map((feature) => (
                                    <li key={feature.title}>
                                        <h3>{feature.title}</h3>
                                        <p>{feature.text}</p>
                                    </li>
                                ))}
                            </ul>
                        </div>

                        <div className="landing-shot-frame">
                            <img
                                src={mediaLibraryScreenshot}
                                alt="The Media Library showing four cat statue models"
                                loading="lazy"
                            />
                            <div className="landing-glass landing-build-card" aria-hidden="true">
                                <div className="landing-build-card-head">
                                    <strong>Fox</strong>
                                    <small>Source photos</small>
                                </div>
                                <div className="landing-thumbs">
                                    {FOX_PHOTOS.map((photo) => (
                                        <img key={photo} src={photo} alt="" />
                                    ))}
                                    <span>+{FOX_PHOTO_COUNT - FOX_PHOTOS.length}</span>
                                </div>
                            </div>
                        </div>
                    </div>
                </section>

                <section className="landing-panel is-dark" id="models">
                    <div className="landing-container">
                        <div className="landing-section-head">
                            <h2>Models built in Genesis.</h2>
                            <p className="landing-lead">
                                Each one started as a set of photos or a short video.
                            </p>
                        </div>
                        <ul className="landing-gallery">
                            {GALLERY.map((model) => (
                                <li key={model.name}>
                                    <img src={model.image} alt={`${model.name} model`} loading="lazy" />
                                    <span className="landing-gallery-caption">
                                        <strong>{model.name}</strong>
                                        <small>{model.detail}</small>
                                    </span>
                                </li>
                            ))}
                        </ul>
                    </div>
                </section>

                <section className="landing-panel is-dark is-grid" id="how-it-works">
                    <div className="landing-container">
                        <div className="landing-section-head">
                            <h2>Three steps from photos to a model.</h2>
                            <p className="landing-lead">
                                You take the photos. Genesis builds the model in the cloud while you carry on
                                in your browser.
                            </p>
                        </div>
                        <ol className="landing-steps">
                            <li>
                                <div className="landing-step-ui" aria-hidden="true">
                                    <div className="landing-step-ui-head">
                                        <strong>Add photos</strong>
                                        <small>{FOX_PHOTO_COUNT} added</small>
                                    </div>
                                    <div className="landing-thumbs">
                                        {FOX_PHOTOS.map((photo) => (
                                            <img key={photo} src={photo} alt="" />
                                        ))}
                                        <span>+{FOX_PHOTO_COUNT - FOX_PHOTOS.length}</span>
                                    </div>
                                    <p className="landing-step-note">2 blurry shots flagged. Remove them before you build.</p>
                                    <span className="landing-step-button">Build model</span>
                                </div>
                                <StepText index={0} />
                            </li>
                            <li>
                                <div className="landing-step-ui" aria-hidden="true">
                                    <div className="landing-step-ui-head">
                                        <strong>Fox</strong>
                                        <small>Started a min ago</small>
                                    </div>
                                    <ul className="landing-build-list">
                                        {BUILD_STEPS.map((step) => (
                                            <li key={step.label} className={step.state}>
                                                <span className="landing-build-dot" />
                                                <span>{step.label}</span>
                                                <span className="landing-build-value">{step.value}</span>
                                                {step.progress !== undefined && (
                                                    <span className="landing-bar">
                                                        <span style={{ width: `${step.progress * 100}%` }} />
                                                    </span>
                                                )}
                                            </li>
                                        ))}
                                    </ul>
                                    <p className="landing-step-note">You can close this tab while it builds.</p>
                                </div>
                                <StepText index={1} />
                            </li>
                            <li>
                                <div className="landing-step-ui" aria-hidden="true">
                                    <div className="landing-step-ready">
                                        <img src={foxModelImage} alt="" loading="lazy" />
                                        <span>
                                            <strong>Fox is ready</strong>
                                            <small>From the sample photo set</small>
                                        </span>
                                    </div>
                                    <ul className="landing-step-menu">
                                        {READY_ACTIONS.map((action) => (
                                            <li key={action}>
                                                {action}
                                                {action === 'Export' && <small>PLY, OBJ, GLB, STL</small>}
                                            </li>
                                        ))}
                                    </ul>
                                </div>
                                <StepText index={2} />
                            </li>
                        </ol>
                        <p className="landing-video-note">
                            <Icon name="video" size={18} />
                            Shot a video instead? The Video Frame Extractor pulls the frames out for you.
                        </p>
                    </div>
                </section>

                <section className="landing-panel is-light" id="plans">
                    <div className="landing-container">
                        <div className="landing-plans-head">
                            <h2>Plans</h2>
                            <p>Prices are still being set. Free stays free.</p>
                        </div>
                        <div className="landing-billing" role="group" aria-label="Billing">
                            {['monthly', 'annual'].map((option) => (
                                <button
                                    key={option}
                                    type="button"
                                    aria-pressed={billing === option}
                                    onClick={() => {
                                        setBilling(option);
                                    }}
                                >
                                    {option === 'monthly' ? 'Monthly' : 'Annual'}
                                </button>
                            ))}
                        </div>
                        <div className="landing-plans">
                            {PLANS.map((plan) => (
                                <article key={plan.id} className="landing-plan">
                                    <div className="landing-plan-image">
                                        <img src={PLAN_IMAGES[plan.id]} alt="" loading="lazy" />
                                        <h3>{plan.name.replace('Genesis ', '')}</h3>
                                    </div>
                                    <div className="landing-plan-body">
                                        <p className="landing-plan-price">
                                            <strong>${'\u2013'}</strong> / {billing === 'monthly' ? 'month' : 'year'}
                                        </p>
                                        <p className="landing-plan-billed">
                                            {billing === 'monthly' ? 'Billed monthly' : 'Billed yearly'}
                                        </p>
                                        <p className="landing-plan-audience">{plan.description}</p>
                                        <ul>
                                            {plan.features.map((feature) => (
                                                <li key={feature}>
                                                    <Icon name="check" size={14} />
                                                    {feature}
                                                </li>
                                            ))}
                                        </ul>
                                        <PillButton tone={plan.isFeatured ? 'pink' : 'dark'} isWide onClick={getStarted}>
                                            {plan.id === 'free' ? 'Start free' : `Choose ${plan.name.replace('Genesis ', '')}`}
                                        </PillButton>
                                    </div>
                                </article>
                            ))}
                        </div>
                    </div>
                </section>

                <section className="landing-panel is-dark is-grain landing-cta">
                    <div className="landing-container landing-cta-inner">
                        <div>
                            <h2>Pick an object<br />on your desk.</h2>
                            <PillButton onClick={getStarted}>Get started free</PillButton>
                        </div>
                        <img className="landing-cta-render" src={catSideImage} alt="" aria-hidden="true" loading="lazy" />
                    </div>
                </section>
            </main>

            <footer className="landing-container landing-footer">
                {logo}
                <p>{'\u00a9'} 2026 CoDe-Fine, a GAM300 student project</p>
            </footer>
        </div>
    );
}

export default LandingScreen;