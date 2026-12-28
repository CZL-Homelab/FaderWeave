// SPDX-License-Identifier: AGPL-3.0-only
// Drives the real window offscreen. The devices belong to the private server
// from pipewire.mjs. Files stay in a temporary folder.
#include "record_file.hpp"
#include "studio.hpp"
#include <QApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QTest>
#include <filesystem>
#include <iostream>

using namespace fw;
using namespace fw::desktop;

namespace {
#define check(condition) do { if (!(condition)) { \
    std::cerr << __FILE__ << ':' << __LINE__ << ": " #condition "\n"; std::_Exit(1); } } while (false)

QVariant evaluate(QWebEnginePage* page, const QString& script) {
    QVariant result;
    bool done = false;
    page->runJavaScript(script, [&](const QVariant& value) { result = value; done = true; });
    check(QTest::qWaitFor([&] { return done; }, 5000));
    return result;
}
bool eventually(QWebEnginePage* page, const QString& script) {
    QElapsedTimer timer;
    for (timer.start(); timer.elapsed() < 8000; QTest::qWait(30)) if (evaluate(page, script).toBool()) return true;
    std::cerr << evaluate(page, QStringLiteral("document.body.innerText")).toString().left(2000).toStdString() << '\n';
    return false;
}
void click(QWebEnginePage* page, const char* action) {
    if (eventually(page, QStringLiteral("(()=>{const e=document.querySelector('[data-action=\"%1\"]:enabled');"
        "if(e)e.click();return Boolean(e)})()").arg(QLatin1String(action)))) return;
    std::cerr << "No control for " << action << '\n';
    std::_Exit(1);
}

void files() {
    QTemporaryDir folder;
    check(folder.isValid());
    const auto root = folder.path().toStdString();
    const std::vector<std::uint8_t> header(44, 7), sound(6000, 9);
    const auto write = [&](const std::string& path) {
        const auto sink = waveFile(path);
        if (sink->open() != RecordError::none) return false;
        // The second batch is cut off, as after a full disk.
        return sink->append(header) && sink->append(sound) && sink->append(sound) && sink->seal(header, 6044);
    };
    check(write(root + "/take.wav"));
    check(std::filesystem::file_size(root + "/take.wav") == 6044);
    check(std::filesystem::status(root + "/take.wav").permissions() ==
        (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
    check(waveFile(root + "/take.wav")->open() == RecordError::exists);
    std::filesystem::create_symlink(root + "/elsewhere.wav", root + "/link.wav");
    check(waveFile(root + "/link.wav")->open() == RecordError::exists);
    check(!std::filesystem::exists(root + "/elsewhere.wav"));
    for (const auto& path : {std::string("take2.wav"), root + "/take.mp3", root + "/absent/take.wav", root + "/.wav", std::string()})
        check(waveFile(path)->open() == RecordError::destination);
    // A linked folder is normal on systems where /home is a link.
    std::filesystem::create_directory(root + "/real");
    std::filesystem::create_directory_symlink(root + "/real", root + "/music");
    check(write(root + "/music/take.wav") && std::filesystem::exists(root + "/real/take.wav"));
}

void boundaries(QWebEnginePage* page) {
    // Inline code, other origins and other documents stay out.
    evaluate(page, QStringLiteral(
        "window.probe={};"
        "const s=document.createElement('script');s.textContent='window.probe.inline=true';document.head.append(s);"
        "try{probe.eval=new Function('return true')()}catch{probe.eval=false}"
        "for(const u of ['https://example.invalid/','file:///etc/hostname','faderweave://other/','/missing'])"
        "fetch(u).then(r=>{if(r.ok)probe.fetched=u}).catch(()=>{}).finally(()=>{probe.done=(probe.done??0)+1});"
        "navigator.mediaDevices?.getUserMedia({audio:true}).then(()=>{probe.mic=true}).catch(()=>{});"
        "window.open('https://example.invalid/');"));
    check(eventually(page, QStringLiteral("probe.done===4")));
    check(evaluate(page, QStringLiteral("!probe.inline&&!probe.eval&&!probe.fetched&&!probe.mic")).toBool());
    evaluate(page, QStringLiteral("location.href='https://example.invalid/'"));
    evaluate(page, QStringLiteral("location.href='/apps/studio/deck.html'"));
    QTest::qWait(200);
    check(page->url() == Page::address(QStringLiteral("/")));
    check(evaluate(page, QStringLiteral("faderweave.platform==='linux'&&!document.querySelector('[data-action=hydra]')")).toBool());
}

void assign(QWebEnginePage* page, const char* slot, const char* prefix, const char* title) {
    check(eventually(page, QStringLiteral(
        "(()=>{const s=document.querySelector('[data-slot=\"%1\"] select');"
        "const o=[...s?.options??[]].find(o=>o.value.startsWith('%2:')&&o.text.includes('%3'));"
        "if(!o)return false;s.value=o.value;s.dispatchEvent(new Event('change',{bubbles:true}));return true})()")
        .arg(QLatin1String(slot), QLatin1String(prefix), QLatin1String(title))));
}

void mixing(Studio& studio, QWebEnginePage* page) {
    const auto idle = QStringLiteral("Boolean(document.querySelector('[data-action=\"probe\"]'))");
    const auto live = QStringLiteral("document.querySelector('.audio-state.on')?.parentElement.innerText.includes('PipeWire')"
        "&&/\\d+ smp/.test(document.querySelector('.audio-state').parentElement.innerText)");
    click(page, "devices");
    assign(page, "in1", "l", "Test headphones");
    assign(page, "bus.A1", "o", "Test cable");
    click(page, "apply-devices");
    click(page, "route");
    const auto start = [&] {
        click(page, "run-audio");
        click(page, "confirm-start");
        check(eventually(page, live));
    };
    start();
    QTest::keyClick(studio.focusWidget() ? studio.focusWidget() : &studio, Qt::Key_F8);
    check(eventually(page, idle));

    // The control pad is optional. Closing it keeps the mix.
    start();
    click(page, "deck");
    Pad* pad = nullptr;
    check(QTest::qWaitFor([&] {
        for (auto* window : QApplication::topLevelWidgets()) if (auto* found = qobject_cast<Pad*>(window)) pad = found;
        return pad != nullptr;
    }, 5000));
    check(eventually(pad->document(), QStringLiteral("document.querySelectorAll('article').length>0")));
    check(evaluate(pad->document(), QStringLiteral("document.querySelector('[data-id=\"in1\"] [data-cmd=\"mute\"]').click()")).isNull());
    check(eventually(page, QStringLiteral("document.querySelector('.strip[data-id=\"in1\"] .mute').ariaPressed==='true'")));
    pad->close();
    QTest::qWait(200);
    check(evaluate(page, live).toBool());

    // Sleep stops audio. It stays stopped afterwards.
    studio.suspend(true);
    check(eventually(page, idle));
    studio.suspend(false);
    QTest::qWait(200);
    check(evaluate(page, idle).toBool());
    start();
    click(page, "stop-engine");
    check(eventually(page, idle));
    click(page, "save");
    check(eventually(page, QStringLiteral("(()=>{const e=document.querySelector('#scene-title');"
        "if(e)e.value='Kept';return Boolean(e)})()")));
    click(page, "save-scene");
    check(eventually(page, QStringLiteral("document.querySelector('.library').innerText.includes('Kept')")));
    start();
}
QWebEnginePage* document(Studio& studio) {
    studio.begin();
    auto* const page = studio.findChild<QWebEngineView*>()->page();
    check(eventually(page, QStringLiteral("Boolean(document.querySelector('[data-action=\"probe\"]'))")));
    return page;
}
} // namespace

int main(int argc, char** argv) {
    const auto expected = qEnvironmentVariable("FW_SYNTHETIC_PIPEWIRE");
    if (expected.isEmpty() || expected != qEnvironmentVariable("PIPEWIRE_RUNTIME_DIR") ||
        qEnvironmentVariableIsSet("PIPEWIRE_REMOTE") || !std::filesystem::exists(expected.toStdString() + "/pipewire-0") ||
        !qEnvironmentVariable("XDG_DATA_HOME").startsWith(QFileInfo(expected).path())) {
        std::cerr << "Run this test through tests/linux/pipewire.mjs. It must not reach a real audio session.\n";
        return 2;
    }
    qputenv("QT_QPA_PLATFORM", "offscreen");
    Resources::registerScheme();
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("FaderWeave"));
    QApplication::setQuitOnLastWindowClosed(false);
    files();
    std::cout << "Recording files passed\n" << std::flush;
    {
        Studio studio(false);
        auto* const page = document(studio);
        boundaries(page);
        std::cout << "Page boundaries passed\n" << std::flush;
        mixing(studio, page);
        std::cout << "Window, mix, control pad and sleep passed\n" << std::flush;
        // Close the window while sound is still running.
    }
    std::cout << "Closing during a mix passed\n" << std::flush;
    {
        Studio studio(false);
        auto* const page = document(studio);
        click(page, "scenes");
        check(eventually(page, QStringLiteral("document.querySelector('.saved strong')?.textContent==='Kept'")));
        std::cout << "Scene after restart passed\n";
    }
}
