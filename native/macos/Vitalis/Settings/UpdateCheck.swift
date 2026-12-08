import Foundation

// The update check of the About tab (ADR 0006, contracts.md "GitHub releases").
//
// The core builds the URL and reads the answer. The shell only carries the request: this file sets the User-Agent, the
// timeouts and no cookies or cache, runs the request off the main thread and calls the core on the main thread only.
// While the build has no repository, the core gives no URL and no request is made.

/// Carries one HTTPS request. The answer is the status and the body.
protocol UpdateTransport {
    func send(_ request: URLRequest) async throws -> (status: Int, body: Data)
}

/// An answer of the update check that the transport does not read.
enum UpdateTransportError: Error {
    /// The body is longer than `URLSessionUpdateTransport.maxBodyBytes`.
    case bodyTooLarge
}

/// The transport of the app: an ephemeral `URLSession`, so nothing is stored (no cookies, no cache, no credentials).
struct URLSessionUpdateTransport: UpdateTransport {
    /// Seconds without data before the request fails.
    static let requestTimeout: TimeInterval = 10
    /// Seconds for the whole request.
    static let resourceTimeout: TimeInterval = 15
    /// The most body an answer may have, 1 MiB. The release answer of GitHub is a few kilobytes; a longer one is not read.
    static let maxBodyBytes = 1 << 20

    func send(_ request: URLRequest) async throws -> (status: Int, body: Data) {
        let configuration = URLSessionConfiguration.ephemeral
        configuration.timeoutIntervalForRequest = Self.requestTimeout
        configuration.timeoutIntervalForResource = Self.resourceTimeout
        configuration.httpCookieStorage = nil
        configuration.httpShouldSetCookies = false
        configuration.urlCache = nil
        configuration.requestCachePolicy = .reloadIgnoringLocalCacheData
        configuration.waitsForConnectivity = false
        let session = URLSession(configuration: configuration)
        defer { session.finishTasksAndInvalidate() }
        // The redirects are checked by the delegate: only HTTPS, and only on the host the request named.
        let (bytes, response) = try await session.bytes(for: request, delegate: UpdateRedirectGuard(requestedHost: request.url?.host))
        if response.expectedContentLength > Int64(Self.maxBodyBytes) { throw UpdateTransportError.bodyTooLarge }
        let body = try await Self.readBody(bytes, limit: Self.maxBodyBytes)
        return ((response as? HTTPURLResponse)?.statusCode ?? 0, body)
    }

    /// Reads the bytes of an answer, up to `limit`. The read stops at the first byte past the limit, so a long answer is never
    /// held in memory.
    static func readBody<Bytes: AsyncSequence>(_ bytes: Bytes, limit: Int) async throws -> Data where Bytes.Element == UInt8 {
        var body = Data()
        for try await byte in bytes {
            guard body.count < limit else { throw UpdateTransportError.bodyTooLarge }
            body.append(byte)
        }
        return body
    }
}

/// Which redirects the update check follows: HTTPS only, and only to the host the request named (`api.github.com`).
enum UpdateRedirectRule {
    static func allows(_ url: URL?, requestedHost: String?) -> Bool {
        guard let url, let requestedHost else { return false }
        return url.scheme?.lowercased() == "https" && url.host?.lowercased() == requestedHost.lowercased()
    }
}

/// Refuses a redirect that `UpdateRedirectRule` does not allow. The request then ends with its 3xx answer, which the core reads
/// as a failed check.
final class UpdateRedirectGuard: NSObject, URLSessionTaskDelegate {
    private let requestedHost: String?

    init(requestedHost: String?) {
        self.requestedHost = requestedHost
        super.init()
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                    newRequest request: URLRequest, completionHandler: @escaping (URLRequest?) -> Void) {
        completionHandler(UpdateRedirectRule.allows(request.url, requestedHost: requestedHost) ? request : nil)
    }
}

/// What the update card shows.
enum UpdateStatus: Equatable {
    case idle
    case checking
    case notConfigured
    case upToDate
    case available(version: String, releaseURL: URL?)
    case notFound
    case rateLimited
    case failed
}

enum UpdateRequest {
    /// The request of a check: a GET with `User-Agent: Vitalis/<version>`. No account, token, cookie or query string.
    static func make(url: URL, version: String) -> URLRequest {
        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: URLSessionUpdateTransport.requestTimeout)
        request.httpMethod = "GET"
        request.httpShouldHandleCookies = false
        request.setValue("Vitalis/\(version)", forHTTPHeaderField: "User-Agent")
        return request
    }

    /// The release page the window opens: only a page of GitHub, so the answer of the network never decides the host.
    static func isReleasePage(_ url: URL) -> Bool {
        url.scheme == "https" && url.host == "github.com"
    }
}

/// The state of the update card and the check behind it. Main actor: the core handle belongs to the main thread.
@MainActor
final class UpdateCheckModel: ObservableObject {
    @Published private(set) var status: UpdateStatus = .idle
    private let core: SettingsCore
    private let transport: UpdateTransport
    private let version: String
    private let clock: () -> Date

    init(core: SettingsCore, transport: UpdateTransport = URLSessionUpdateTransport(), version: String = CoreBridge.coreVersion,
         clock: @escaping () -> Date = Date.init) {
        self.core = core
        self.transport = transport
        self.version = version
        self.clock = clock
    }

    /// True while a check runs: the button is off then.
    var isChecking: Bool { status == .checking }

    /// Checks now. With no repository there is no request.
    func check() async {
        guard status != .checking else { return }
        let url: URL?
        do {
            url = try core.updateRequestURL()
        } catch {
            status = .failed
            return
        }
        guard let url else {
            status = .notConfigured
            return
        }
        status = .checking
        var answerStatus = 0
        var body = Data()
        do {
            // The await leaves the main thread: URLSession runs the transfer elsewhere.
            let answer = try await transport.send(UpdateRequest.make(url: url, version: version))
            answerStatus = answer.status
            body = answer.body
        } catch {
            // No answer: the core is told status 0, which it reads as a failed check.
            answerStatus = 0
            body = Data()
        }
        let nowMs = Int64((clock().timeIntervalSince1970 * 1000).rounded())
        do {
            let outcome = try core.evaluateUpdate(httpStatus: UInt16(clamping: max(answerStatus, 0)), body: body, nowMs: nowMs)
            status = UpdateCheckModel.status(of: outcome)
        } catch {
            status = .failed
        }
    }

    static func status(of outcome: UpdateOutcome) -> UpdateStatus {
        switch outcome.status {
        case .updateAvailable:
            return .available(version: outcome.latest ?? "", releaseURL: outcome.releaseUrl.flatMap(URL.init(string:)))
        case .upToDate: return .upToDate
        case .rateLimited: return .rateLimited
        case .notFound: return .notFound
        case .notConfigured: return .notConfigured
        case .error: return .failed
        }
    }
}
