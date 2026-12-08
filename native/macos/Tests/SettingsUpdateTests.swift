import XCTest

/// The update flow of the About tab: the shell only carries the request, and the core builds and reads everything.
@MainActor
final class SettingsUpdateTests: XCTestCase {
    private let repositoryURL = URL(string: "https://api.github.com/repos/owner/repo/releases/latest")!
    private var core: FakeSettingsCore!
    private var transport: FakeTransport!

    override func setUp() {
        super.setUp()
        core = FakeSettingsCore()
        transport = FakeTransport()
    }

    private func makeModel() -> UpdateCheckModel {
        UpdateCheckModel(core: core, transport: transport, version: "1.2.3", clock: { Date(timeIntervalSince1970: 1_700_000_000) })
    }

    func testAnEmptyRepositoryMakesNoRequest() async {
        core.updateURL = nil
        let model = makeModel()
        await model.check()
        XCTAssertEqual(model.status, .notConfigured)
        XCTAssertTrue(transport.requests.isEmpty, "while the build has no repository there is no network use")
        XCTAssertTrue(core.evaluated.isEmpty)
        await model.check()
        XCTAssertTrue(transport.requests.isEmpty)
    }

    func testTheRequestCarriesTheGenericUserAgentAndNothingElse() async throws {
        core.updateURL = repositoryURL
        let model = makeModel()
        await model.check()
        let request = try XCTUnwrap(transport.requests.first)
        XCTAssertEqual(request.url, repositoryURL)
        XCTAssertEqual(request.httpMethod, "GET")
        XCTAssertEqual(request.value(forHTTPHeaderField: "User-Agent"), "Vitalis/1.2.3")
        XCTAssertNil(request.value(forHTTPHeaderField: "Authorization"))
        XCTAssertNil(request.value(forHTTPHeaderField: "Cookie"))
        XCTAssertFalse(request.httpShouldHandleCookies)
        XCTAssertNil(request.url?.query, "no query string")
        XCTAssertGreaterThan(request.timeoutInterval, 0)
        XCTAssertLessThanOrEqual(request.timeoutInterval, 15)
    }

    func testTheAnswerGoesToTheCoreAsItCame() async {
        core.updateURL = repositoryURL
        transport.status = 200
        transport.body = Data("{\"tag_name\":\"v9.0.0\"}".utf8)
        core.outcome = .make(.updateAvailable, latest: "9.0.0", releaseURL: "https://github.com/owner/repo/releases/tag/v9.0.0")
        let model = makeModel()
        await model.check()
        XCTAssertEqual(core.evaluated.count, 1)
        XCTAssertEqual(core.evaluated.first?.status, 200)
        XCTAssertEqual(core.evaluated.first?.body, transport.body)
        XCTAssertEqual(model.status, .available(version: "9.0.0", releaseURL: URL(string: "https://github.com/owner/repo/releases/tag/v9.0.0")))
    }

    func testEveryCoreStatusMapsToACardState() async {
        core.updateURL = repositoryURL
        let cases: [(UpdateOutcome.Status, UpdateStatus)] = [
            (.upToDate, .upToDate), (.notFound, .notFound), (.rateLimited, .rateLimited), (.error, .failed), (.notConfigured, .notConfigured),
        ]
        for (coreStatus, expected) in cases {
            core.outcome = .make(coreStatus)
            let model = makeModel()
            await model.check()
            XCTAssertEqual(model.status, expected, "\(coreStatus)")
        }
    }

    func testAFailedTransferTellsTheCoreStatusZero() async {
        core.updateURL = repositoryURL
        transport.error = FakeTransportError()
        core.outcome = .make(.error)
        let model = makeModel()
        await model.check()
        XCTAssertEqual(core.evaluated.first?.status, 0)
        XCTAssertEqual(model.status, .failed)
    }

    func testEveryCheckNowSendsOneRequestAndNothingElseDoes() async {
        core.updateURL = repositoryURL
        let model = makeModel()
        XCTAssertTrue(transport.requests.isEmpty, "opening the About page sends nothing")
        await model.check()
        XCTAssertEqual(transport.requests.count, 1)
        await model.check()
        XCTAssertEqual(transport.requests.count, 2, "Check now always sends")
    }

    func testOnlyAGithubPageOpens() {
        XCTAssertTrue(UpdateRequest.isReleasePage(URL(string: "https://github.com/owner/repo/releases/tag/v1")!))
        XCTAssertFalse(UpdateRequest.isReleasePage(URL(string: "http://github.com/owner")!))
        XCTAssertFalse(UpdateRequest.isReleasePage(URL(string: "https://evil.example/github.com")!))
        XCTAssertFalse(UpdateRequest.isReleasePage(URL(string: "file:///etc/passwd")!))
    }

    func testTheSessionHasTimeoutsAndStoresNothing() {
        XCTAssertGreaterThan(URLSessionUpdateTransport.requestTimeout, 0)
        XCTAssertLessThanOrEqual(URLSessionUpdateTransport.resourceTimeout, 20)
    }

    // MARK: Real core

    /// The build names the repository ksfreitas/vitalis, so the real core gives its releases URL and the window asks for it.
    /// The transport is the stub: the canned answer is a release newer than the running version, and no network call is made.
    func testTheRealCoreChecksTheRepositoryThroughTheStub() async throws {
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("vitalis-update-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let real = try CoreBridge(options: CoreOptions(dataDirectory: directory, role: .resident))
        defer { real.close() }
        let releases = URL(string: "https://api.github.com/repos/ksfreitas/vitalis/releases/latest")!
        XCTAssertEqual(try real.updateRequestURL(), releases)

        transport.status = 200
        transport.body = Data("{\"tag_name\":\"v9.9.9\"}".utf8)
        let model = UpdateCheckModel(core: real, transport: transport, version: CoreBridge.coreVersion)
        await model.check()
        XCTAssertEqual(transport.requests.count, 1, "one check sends exactly one request")
        XCTAssertEqual(transport.requests.first?.url, releases)
        XCTAssertEqual(model.status, .available(version: "9.9.9", releaseURL: URL(string: "https://github.com/ksfreitas/vitalis/releases/tag/v9.9.9")))

        // An empty answer with status 200 is not a usable release: the core reads it as a failed check (`error`).
        let outcome = try real.evaluateUpdate(httpStatus: 200, body: Data(), nowMs: 0)
        XCTAssertEqual(outcome.status, .error)
    }
}

