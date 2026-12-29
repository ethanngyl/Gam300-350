/*!************************************************************************
\file LandingScreen.jsx
\author Bryan Lim Jun Jie
\par DP email: bryanjunjie.lim@digipen.edu
\par Course: csd3401f26
\par Software Engineering Project 5
\date 25-11-2026 (Orbit redesign 29-12-2026)
\brief
The landing page signed-out visitors see first, in the "Orbit" direction:
a black page whose hero is a real Genesis model you can drag round.
Top to bottom:
- a floating pill bar: the logo, Product, Models, Plans, Log in and
  Get started;
- the hero: the headline and button over the cat statue sample model as
  coloured points (OrbitModel.jsx), which builds itself from six camera
  positions, then turns and can be dragged; a "Drag to turn the model"
  pill under it;
- Product: a screenshot of the Media Library in a window, then four cards,
  each with a piece of the app (adding photos, aligned points, the build's
  progress, the finished model's menu);
- Models: a gallery of models built in Genesis;
- Plans (plans.js), with a Monthly / Annual switch;
- the closing call to action, and the footer.
"Log in" opens the login screen; "Get started", "Get started free" and the
plan buttons open it on create-account. The pictures are our own (landing/): screenshots of the
real app, renders of the cat statue and fox sample models (engine/assets/
samples), five of the fox photos from "Sample Image Set", and the cat
statue's points. The page stays black in both themes.
- LandingScreen({ onLogIn, onGetStarted })
React component.
**************************************************************************/

import { useRef, useState } from 'react';
import Icon from './Icons.jsx';
import OrbitModel from './OrbitModel.jsx';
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
    { id: 'plans', label: 'Plans' },
];

// Five of the 50 fox photos in "Sample Image Set", shown as small thumbnails.
const FOX_PHOTOS = [foxPhoto1, foxPhoto2, foxPhoto3, foxPhoto4, foxPhoto5];
const FOX_PHOTO_COUNT = 50;

// The build progress on the third card.
const BUILD_STEPS = [
    { label: 'Photos checked', value: `${FOX_PHOTO_COUNT} / ${FOX_PHOTO_COUNT}`, state: 'is-done' },
    { label: 'Building model', value: '58%', state: 'is-active', progress: 0.58 },
    { label: 'Ready to view', value: '\u2013', state: 'is-pending' },
];

// The finished model's menu on the fourth card.
const READY_ACTIONS = ['Open in viewer', 'Add to a scene', 'Export'];

// The models gallery. The first one is shown large.
const GALLERY = [
    { name: 'Cat statue', detail: 'Sample model', image: catFrontImage },
    { name: 'Fox', detail: 'From the sample photo set', image: foxModelImage },
    { name: 'Cat statue side scan', detail: 'Sample model', image: catSideImage },
];

// The picture at the top of each plan's card.
const PLAN_IMAGES = { free: catTurnedImage, pro: catFrontImage, max: catSideImage };

function scrollToSection(sectionId) {
    document.getElementById(sectionId)?.scrollIntoView({ behavior: 'smooth', block: 'start' });
}

function Thumbnails() {
    return (
        <div className="landing-thumbs">
            {FOX_PHOTOS.map((photo) => (
                <img key={photo} src={photo} alt="" />
            ))}
            <span>+{FOX_PHOTO_COUNT - FOX_PHOTOS.length}</span>
        </div>
    );
}

function LandingScreen({ onLogIn, onGetStarted }) {
    const [billing, setBilling] = useState('monthly');
    const heroActionsRef = useRef(null);

    function logIn() {
        onLogIn();
    }

    // "Get started" and the plan buttons: straight to create-account.
    function getStarted() {
        onGetStarted();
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
                </nav>
                <button type="button" className="landing-button is-ghost is-small" onClick={logIn}>Log in</button>
                <button type="button" className="landing-button is-pink is-small" onClick={getStarted}>Get started</button>
            </header>

            <main>
                <section className="landing-hero">
                    <OrbitModel
                        className="landing-hero-model"
                        clearBelowRef={heroActionsRef}
                        label="The cat statue sample model as coloured points. Drag to turn it."
                    />
                    <h1>Build 3D models<br />from photos.</h1>
                    <p>
                        Upload 40 to 80 photos of an object, or a walkaround video. This cat statue was
                        rebuilt in Genesis. Drag it round.
                    </p>
                    <div className="landing-hero-actions" ref={heroActionsRef}>
                        <button type="button" className="landing-button is-pink is-large" onClick={getStarted}>
                            Get started free
                        </button>
                        <span className="landing-free-note">Free plan, no card needed.</span>
                    </div>
                    <span className="landing-hint" aria-hidden="true">Drag to turn the model</span>
                </section>

                <section className="landing-section" id="product">
                    <div className="landing-container">
                        <div className="landing-section-head">
                            <h2>Check, build, stage and export in one workspace.</h2>
                            <p>The same workspace you log in to, built for objects you can walk around.</p>
                        </div>
                        <div className="landing-window">
                            <img
                                src={mediaLibraryScreenshot}
                                alt="The Media Library showing cat statue models"
                                loading="lazy"
                            />
                        </div>
                        <ul className="landing-cards">
                            <li>
                                <div className="landing-card-art" aria-hidden="true">
                                    <Thumbnails />
                                </div>
                                <h3>Add photos or video</h3>
                                <p>Drop in an overlapping set from any camera, or pull frames from a walkaround.</p>
                            </li>
                            <li>
                                <div className="landing-card-art">
                                    <img src={foxPointsImage} alt="Sparse coloured points in the shape of the fox" loading="lazy" />
                                </div>
                                <h3>Cameras aligned</h3>
                                <p>Blurry and duplicate shots are flagged, then every photo is placed in 3D.</p>
                            </li>
                            <li>
                                <div className="landing-card-art" aria-hidden="true">
                                    <div className="landing-panel">
                                        <div className="landing-panel-head">
                                            <strong>Fox</strong>
                                            <small>Started a min ago</small>
                                        </div>
                                        <ul className="landing-progress">
                                            {BUILD_STEPS.map((step) => (
                                                <li key={step.label} className={step.state}>
                                                    <span className="landing-dot" />
                                                    <span>{step.label}</span>
                                                    <span className="landing-progress-value">{step.value}</span>
                                                    {step.progress !== undefined && (
                                                        <span className="landing-bar">
                                                            <span style={{ width: `${step.progress * 100}%` }} />
                                                        </span>
                                                    )}
                                                </li>
                                            ))}
                                        </ul>
                                    </div>
                                </div>
                                <h3>Built in the cloud</h3>
                                <p>Close the tab while it builds. Genesis tells you when it's ready.</p>
                            </li>
                            <li>
                                <div className="landing-card-art" aria-hidden="true">
                                    <div className="landing-panel">
                                        <ul className="landing-menu">
                                            {READY_ACTIONS.map((action) => (
                                                <li key={action}>
                                                    {action}
                                                    {action === 'Export' && <small>PLY, OBJ, GLB, STL</small>}
                                                </li>
                                            ))}
                                        </ul>
                                    </div>
                                </div>
                                <h3>Stage and export</h3>
                                <p>Drop it into a scene, or take it into Blender, Unity and other 3D tools.</p>
                            </li>
                        </ul>
                        <p className="landing-video-note">
                            <Icon name="video" size={18} />
                            Shot a video instead? The Video Frame Extractor pulls the frames out for you.
                        </p>
                    </div>
                </section>

                <section className="landing-section" id="models">
                    <div className="landing-container">
                        <div className="landing-section-head">
                            <h2>Models built in Genesis.</h2>
                            <p>Each one started as a set of photos or a short video.</p>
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

                <section className="landing-section" id="plans">
                    <div className="landing-container">
                        <div className="landing-section-head">
                            <h2>Plans</h2>
                            <p>Prices are still being set. Free stays free.</p>
                        </div>
                        <div className="landing-billing" role="group" aria-label="Billing">
                            {['monthly', 'annual'].map((option) => (
                                <button
                                    key={option}
                                    type="button"
                                    aria-pressed={billing === option}
                                    onClick={() => setBilling(option)}
                                >
                                    {option === 'monthly' ? 'Monthly' : 'Annual'}
                                </button>
                            ))}
                        </div>
                        <div className="landing-plans">
                            {PLANS.map((plan) => {
                                const shortName = plan.name.replace('Genesis ', '');
                                return (
                                    <article key={plan.id} className={`landing-plan${plan.isFeatured ? ' is-featured' : ''}`}>
                                        <div className="landing-plan-image">
                                            <img src={PLAN_IMAGES[plan.id]} alt="" loading="lazy" />
                                            <h3>{shortName}</h3>
                                        </div>
                                        <div className="landing-plan-body">
                                            <p className="landing-plan-price">
                                                <strong>${'\u2013'}</strong> / {billing === 'monthly' ? 'month' : 'year'}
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
                                            <button
                                                type="button"
                                                className={`landing-button ${plan.isFeatured ? 'is-pink' : 'is-ghost'}`}
                                                onClick={getStarted}
                                            >
                                                {plan.id === 'free' ? 'Start free' : `Choose ${shortName}`}
                                            </button>
                                        </div>
                                    </article>
                                );
                            })}
                        </div>
                    </div>
                </section>

                <section className="landing-cta">
                    <h2>Pick an object<br />on your desk.</h2>
                    <button type="button" className="landing-button is-pink is-large" onClick={getStarted}>
                        Get started free
                    </button>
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
