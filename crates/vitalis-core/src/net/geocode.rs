//! Place-name geocoding for the weather location: the Open-Meteo search request, the validation
//! of its answer and the JSON the shells read (contracts.md, "Open-Meteo geocoding (weather
//! place)"; ADR 0006).
//!
//! Pure: no I/O and no state. The shell sends `request_url` as an HTTPS GET, hands the status and
//! body to `parse_response`, and passes the places to `places_to_json`. Each search is one user
//! action, so nothing here caches or retries.

use serde::{Deserialize, Serialize};

/// Longest query, in characters, that is sent.
pub const MAX_QUERY_CHARS: usize = 100;
/// Largest response body the core accepts.
pub const MAX_BODY_BYTES: usize = 256 * 1024;
/// Most places kept from one answer.
pub const MAX_RESULTS: usize = 5;

const ENDPOINT: &str = "https://geocoding-api.open-meteo.com/v1/search";
const HEX_DIGITS: &[u8; 16] = b"0123456789ABCDEF";

/// Reasons a geocoding answer cannot be used.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum GeocodeError {
    /// The server answered with a status other than 200.
    Http(u16),
    /// The body is not JSON of the expected shape.
    Parse,
    /// The body is larger than `MAX_BODY_BYTES`.
    TooLarge,
}

/// A place the user can choose for the weather reading.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct Place {
    /// Display name of the place.
    pub name: String,
    /// Country of the place; empty when the answer does not name one.
    pub country: String,
    /// Administrative region, omitted from the JSON when the answer has none.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub admin1: Option<String>,
    /// Latitude in degrees, -90 to 90.
    pub latitude: f64,
    /// Longitude in degrees, -180 to 180.
    pub longitude: f64,
}

/// The top level of the answer. A missing `results` member means no place was found.
#[derive(Deserialize)]
struct RawResponse {
    results: Option<Vec<RawPlace>>,
}

/// One entry of `results`. Every field is optional so that an unusable entry is dropped, not fatal.
#[derive(Deserialize)]
struct RawPlace {
    name: Option<String>,
    country: Option<String>,
    admin1: Option<String>,
    latitude: Option<f64>,
    longitude: Option<f64>,
}

/// Request URL for a place search, or `None` when the trimmed query is empty or longer than
/// `MAX_QUERY_CHARS` characters. `language` is `en` when it starts with `en` (ASCII case
/// ignored) and `pt` otherwise.
pub fn request_url(query: &str, language: &str) -> Option<String> {
    let query = query.trim();
    if query.is_empty() || query.chars().count() > MAX_QUERY_CHARS {
        return None;
    }
    let language = if language.to_ascii_lowercase().starts_with("en") {
        "en"
    } else {
        "pt"
    };
    Some(format!(
        "{ENDPOINT}?name={}&count=5&language={language}&format=json",
        percent_encode(query)
    ))
}

/// Percent-encodes `text` as UTF-8 per RFC 3986: unreserved characters stay as they are, a space
/// becomes `%20`, and every other byte becomes `%XX` in uppercase hex.
fn percent_encode(text: &str) -> String {
    let mut encoded = String::with_capacity(text.len());
    for byte in text.bytes() {
        if byte.is_ascii_alphanumeric() || matches!(byte, b'-' | b'.' | b'_' | b'~') {
            encoded.push(char::from(byte));
        } else {
            encoded.push('%');
            encoded.push(char::from(HEX_DIGITS[usize::from(byte >> 4)]));
            encoded.push(char::from(HEX_DIGITS[usize::from(byte & 0x0F)]));
        }
    }
    encoded
}

/// Evaluates the answer of the search endpoint.
///
/// The size is checked first, then the status: anything but 200 is `Http`. A 200 body must be a
/// JSON object; a missing or empty `results` gives an empty list. Entries without a usable name,
/// with missing coordinates or with coordinates out of range are dropped, and at most
/// `MAX_RESULTS` of the remaining places are kept, in the order the server gave them.
pub fn parse_response(http_status: u16, body: &[u8]) -> Result<Vec<Place>, GeocodeError> {
    if body.len() > MAX_BODY_BYTES {
        return Err(GeocodeError::TooLarge);
    }
    if http_status != 200 {
        return Err(GeocodeError::Http(http_status));
    }
    let response: RawResponse = serde_json::from_slice(body).map_err(|_| GeocodeError::Parse)?;
    Ok(response
        .results
        .unwrap_or_default()
        .into_iter()
        .filter_map(usable_place)
        .take(MAX_RESULTS)
        .collect())
}

/// Converts one entry of `results`, or returns `None` when it has no usable name, when a
/// coordinate is missing, or when a coordinate is out of range.
fn usable_place(raw: RawPlace) -> Option<Place> {
    let name = raw.name?.trim().to_string();
    let latitude = raw.latitude?;
    let longitude = raw.longitude?;
    if name.is_empty()
        || !(-90.0..=90.0).contains(&latitude)
        || !(-180.0..=180.0).contains(&longitude)
    {
        return None;
    }
    let admin1 = raw
        .admin1
        .map(|admin1| admin1.trim().to_string())
        .filter(|admin1| !admin1.is_empty());
    Some(Place {
        name,
        country: raw.country.unwrap_or_default().trim().to_string(),
        admin1,
        latitude,
        longitude,
    })
}

/// Serializes places as the JSON array the shells read. `admin1` is omitted when it is `None`.
pub fn places_to_json(places: &[Place]) -> String {
    // Strings and numbers always serialize (a non-finite number becomes `null`), so this cannot fail.
    serde_json::to_string(places).expect("places serialize")
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::{json, Value};

    const BASE: &str = "https://geocoding-api.open-meteo.com/v1/search";

    /// A hand-written answer in the shape of the Open-Meteo geocoding API, with three results.
    const REALISTIC: &str = r#"{
  "results": [
    {
      "id": 3448439,
      "name": "São Paulo",
      "latitude": -23.5475,
      "longitude": -46.63611,
      "elevation": 760.0,
      "feature_code": "PPLA",
      "country_code": "BR",
      "admin1_id": 3448433,
      "timezone": "America/Sao_Paulo",
      "population": 10021295,
      "country_id": 3469058,
      "country": "Brasil",
      "admin1": "São Paulo"
    },
    {
      "id": 2657896,
      "name": "Zürich",
      "latitude": 47.36667,
      "longitude": 8.55,
      "elevation": 408.0,
      "feature_code": "PPLA",
      "country_code": "CH",
      "timezone": "Europe/Zurich",
      "population": 402762,
      "country_id": 2658434,
      "country": "Suíça",
      "admin1": "Zürich"
    },
    {
      "id": 2993838,
      "name": "Monaco",
      "latitude": 43.73333,
      "longitude": 7.4,
      "elevation": 22.0,
      "feature_code": "PPLC",
      "country_code": "MC",
      "timezone": "Europe/Monaco",
      "population": 38400,
      "country_id": 2993838,
      "country": "Monaco"
    }
  ],
  "generationtime_ms": 1.2
}"#;

    fn url(query: &str, language: &str) -> String {
        request_url(query, language).expect("query should be accepted")
    }

    fn expected_url(encoded_name: &str, language: &str) -> String {
        format!("{BASE}?name={encoded_name}&count=5&language={language}&format=json")
    }

    fn parse(status: u16, body: &str) -> Result<Vec<Place>, GeocodeError> {
        parse_response(status, body.as_bytes())
    }

    fn assert_close(actual: f64, expected: f64) {
        assert!(
            (actual - expected).abs() < 1e-9,
            "{actual} is not {expected}"
        );
    }

    #[test]
    fn request_url_matches_the_contract() {
        assert_eq!(url("Lisboa", "pt"), expected_url("Lisboa", "pt"));
    }

    #[test]
    fn encodes_sao_paulo_as_utf8_with_percent_20_for_the_space() {
        assert_eq!(
            url("São Paulo", "pt"),
            expected_url("S%C3%A3o%20Paulo", "pt")
        );
    }

    #[test]
    fn encodes_zurich_umlaut_as_utf8() {
        assert_eq!(url("Zürich", "en"), expected_url("Z%C3%BCrich", "en"));
    }

    #[test]
    fn encodes_reserved_characters() {
        assert_eq!(url("a&b=c", "pt"), expected_url("a%26b%3Dc", "pt"));
        assert_eq!(
            url("a+b/c?d#e%f", "pt"),
            expected_url("a%2Bb%2Fc%3Fd%23e%25f", "pt")
        );
    }

    #[test]
    fn space_is_percent_20_and_never_plus() {
        assert_eq!(url("New York", "en"), expected_url("New%20York", "en"));
        assert!(!url("New York", "en").contains('+'));
    }

    #[test]
    fn unreserved_characters_are_kept() {
        assert_eq!(url("Az09-._~", "pt"), expected_url("Az09-._~", "pt"));
    }

    #[test]
    fn query_is_trimmed_before_encoding() {
        assert_eq!(
            url("  São Paulo\t", "pt"),
            expected_url("S%C3%A3o%20Paulo", "pt")
        );
    }

    #[test]
    fn language_is_en_when_it_starts_with_en() {
        assert_eq!(url("Berlin", "en"), expected_url("Berlin", "en"));
        assert_eq!(url("Berlin", "en-US"), expected_url("Berlin", "en"));
        assert_eq!(url("Berlin", "EN"), expected_url("Berlin", "en"));
    }

    #[test]
    fn language_is_pt_for_pt_and_for_anything_else() {
        assert_eq!(url("Berlin", "pt"), expected_url("Berlin", "pt"));
        assert_eq!(url("Berlin", "pt-BR"), expected_url("Berlin", "pt"));
        for language in ["de", "fr-FR", "", "xx", "español"] {
            assert_eq!(
                url("Berlin", language),
                expected_url("Berlin", "pt"),
                "language {language:?}"
            );
        }
    }

    #[test]
    fn empty_or_blank_query_is_rejected() {
        for query in ["", "   ", "\t \n"] {
            assert_eq!(request_url(query, "pt"), None, "query {query:?}");
        }
    }

    #[test]
    fn query_longer_than_one_hundred_characters_is_rejected() {
        assert!(request_url(&"a".repeat(100), "pt").is_some());
        assert_eq!(request_url(&"a".repeat(101), "pt"), None);
    }

    #[test]
    fn length_limit_counts_characters_not_bytes() {
        assert!(request_url(&"ã".repeat(100), "pt").is_some());
        assert_eq!(request_url(&"ã".repeat(101), "pt"), None);
    }

    #[test]
    fn length_limit_applies_after_trimming() {
        let padded = format!("  {}  ", "a".repeat(100));
        assert_eq!(
            request_url(&padded, "pt"),
            Some(url(&"a".repeat(100), "pt"))
        );
    }

    #[test]
    fn realistic_answer_yields_three_places_in_order() {
        let places = parse(200, REALISTIC).expect("a 200 answer should parse");
        assert_eq!(places.len(), 3);

        assert_eq!(places[0].name, "São Paulo");
        assert_eq!(places[0].country, "Brasil");
        assert_eq!(places[0].admin1.as_deref(), Some("São Paulo"));
        assert_close(places[0].latitude, -23.5475);
        assert_close(places[0].longitude, -46.63611);

        assert_eq!(places[1].name, "Zürich");
        assert_eq!(places[1].country, "Suíça");
        assert_eq!(places[1].admin1.as_deref(), Some("Zürich"));
        assert_close(places[1].latitude, 47.36667);
        assert_close(places[1].longitude, 8.55);

        assert_eq!(places[2].name, "Monaco");
        assert_eq!(places[2].country, "Monaco");
        assert_eq!(places[2].admin1, None);
        assert_close(places[2].latitude, 43.73333);
        assert_close(places[2].longitude, 7.4);
    }

    #[test]
    fn missing_results_member_is_an_empty_list() {
        assert_eq!(parse(200, r#"{"generationtime_ms": 0.6}"#), Ok(Vec::new()));
    }

    #[test]
    fn empty_results_array_is_an_empty_list() {
        assert_eq!(parse(200, r#"{"results": []}"#), Ok(Vec::new()));
    }

    #[test]
    fn malformed_body_is_a_parse_error() {
        for body in [
            "{not json",
            "",
            "[]",
            "null",
            r#"{"results": "nope"}"#,
            r#"{"results": [{"name": "X", "latitude": "1", "longitude": 1.0}]}"#,
        ] {
            assert_eq!(parse(200, body), Err(GeocodeError::Parse), "body {body:?}");
        }
    }

    #[test]
    fn non_200_status_is_an_http_error_even_with_results() {
        assert_eq!(parse(404, REALISTIC), Err(GeocodeError::Http(404)));
        assert_eq!(parse(500, ""), Err(GeocodeError::Http(500)));
        assert_eq!(
            parse(429, r#"{"error": true, "reason": "Too many requests"}"#),
            Err(GeocodeError::Http(429))
        );
        assert_eq!(parse(204, ""), Err(GeocodeError::Http(204)));
    }

    #[test]
    fn body_over_256_kib_is_too_large() {
        let body = vec![b' '; MAX_BODY_BYTES + 1];
        assert_eq!(parse_response(200, &body), Err(GeocodeError::TooLarge));
    }

    #[test]
    fn body_of_exactly_256_kib_is_read() {
        let mut body = br#"{"results": []}"#.to_vec();
        body.resize(MAX_BODY_BYTES, b' ');
        assert_eq!(parse_response(200, &body), Ok(Vec::new()));
    }

    #[test]
    fn out_of_range_coordinates_are_dropped() {
        let body = json!({
            "results": [
                {"name": "Too far north", "country": "X", "latitude": 90.5, "longitude": 10.0},
                {"name": "Too far east", "country": "X", "latitude": 10.0, "longitude": 180.5},
                {"name": "Pole", "country": "X", "latitude": -90.0, "longitude": 180.0},
                {"name": "Lisboa", "country": "Portugal", "admin1": "Lisboa", "latitude": 38.7167, "longitude": -9.1333}
            ]
        });
        let places = parse(200, &body.to_string()).expect("a 200 answer should parse");
        let names: Vec<&str> = places.iter().map(|place| place.name.as_str()).collect();
        assert_eq!(names, ["Pole", "Lisboa"]);
    }

    #[test]
    fn entries_without_a_usable_name_or_coordinates_are_dropped() {
        let body = json!({
            "results": [
                {"name": "   ", "country": "X", "latitude": 1.0, "longitude": 1.0},
                {"country": "X", "latitude": 1.0, "longitude": 1.0},
                {"name": "No latitude", "country": "X", "longitude": 1.0},
                {"name": "No longitude", "country": "X", "latitude": 1.0},
                {"name": "Kept", "latitude": 1.0, "longitude": 1.0}
            ]
        });
        let places = parse(200, &body.to_string()).expect("a 200 answer should parse");
        assert_eq!(places.len(), 1);
        assert_eq!(places[0].name, "Kept");
        assert_eq!(places[0].country, "");
    }

    #[test]
    fn at_most_five_usable_places_are_kept_in_order() {
        let mut results = vec![
            json!({"name": "Out of range", "country": "X", "latitude": 95.0, "longitude": 0.0}),
        ];
        for index in 1..=7 {
            results.push(json!({
                "name": format!("City {index}"),
                "country": "X",
                "latitude": f64::from(index),
                "longitude": 0.0
            }));
        }
        let body = json!({ "results": results });
        let names: Vec<String> = parse(200, &body.to_string())
            .expect("a 200 answer should parse")
            .into_iter()
            .map(|place| place.name)
            .collect();
        assert_eq!(names, ["City 1", "City 2", "City 3", "City 4", "City 5"]);
    }

    #[test]
    fn places_serialize_with_contract_names_order_and_omitted_admin1() {
        let places = vec![
            Place {
                name: "Zürich".to_string(),
                country: "Suíça".to_string(),
                admin1: Some("Zürich".to_string()),
                latitude: 47.5,
                longitude: 8.5,
            },
            Place {
                name: "Monaco".to_string(),
                country: "Monaco".to_string(),
                admin1: None,
                latitude: 43.7,
                longitude: 7.4,
            },
        ];
        assert_eq!(
            places_to_json(&places),
            r#"[{"name":"Zürich","country":"Suíça","admin1":"Zürich","latitude":47.5,"longitude":8.5},{"name":"Monaco","country":"Monaco","latitude":43.7,"longitude":7.4}]"#
        );
    }

    #[test]
    fn empty_list_serializes_as_empty_array() {
        assert_eq!(places_to_json(&[]), "[]");
    }

    #[test]
    fn parsed_places_serialize_to_the_shell_shape() {
        let text = places_to_json(&parse(200, REALISTIC).expect("a 200 answer should parse"));
        let value: Value = serde_json::from_str(&text).expect("output must be JSON");
        assert_eq!(value[0]["name"], "São Paulo");
        assert_eq!(value[0]["admin1"], "São Paulo");
        assert_eq!(value[2]["name"], "Monaco");
        assert!(value[2].get("admin1").is_none());
        assert_eq!(value.as_array().map(Vec::len), Some(3));
    }
}
