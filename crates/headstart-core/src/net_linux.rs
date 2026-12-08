// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Headstart's only web requests on Linux: an HTTPS GET through ureq, with rustls checking the
//! server against the system's certificates. The same calls as net.rs's WinHTTP ones on Windows.

use std::io::Read;
use std::time::Duration;

/// What a GET answered.
#[derive(Debug)]
pub struct Answer {
    pub status: u32,
    /// The Content-Type header, empty when there was none.
    pub content_type: String,
    pub body: Vec<u8>,
}

/// GETs `https://<host><path>`, refusing a body over `limit` bytes. Redirects are followed.
/// Only a 200's body is read; any other status comes back with an empty body.
pub fn get(host: &str, path: &str, limit: u64) -> Result<Answer, String> {
    let mut body = Vec::new();
    let head = get_into(host, path, limit, &mut |chunk| {
        body.extend_from_slice(chunk);
        Ok(())
    })?;
    Ok(Answer { status: head.status, content_type: head.content_type, body })
}

/// The status and type of an answer whose body went to a sink.
#[derive(Debug)]
pub struct Head {
    pub status: u32,
    /// The Content-Type header, empty when there was none.
    pub content_type: String,
}

/// How many times in a row a download that brings nothing new is asked for again.
const RETRIES: u32 = 4;

/// [`get`], handing the body to `sink` as it arrives instead of keeping it. An error from
/// `sink` stops the download and is returned. Only a 200's body reaches `sink`, so a page
/// served for a 404 is never taken for the file asked for.
///
/// A connection that drops part way is taken up again where it stopped, when the server named
/// the file's version (a strong ETag) to hold the rest to.
pub fn get_into(host: &str, path: &str, limit: u64, sink: &mut dyn FnMut(&[u8]) -> Result<(), String>) -> Result<Head, String> {
    get_url(&format!("https://{host}{path}"), host, path, limit, sink, Duration::from_secs(15), Duration::from_secs(1))
}

/// `stall` is how long the server may send nothing, as WinHTTP's receive timeout: the download
/// itself may take as long as it takes.
fn get_url(url: &str, host: &str, path: &str, limit: u64, sink: &mut dyn FnMut(&[u8]) -> Result<(), String>, stall: Duration, pause: Duration) -> Result<Head, String> {
    // No timeout_recv_body: that one bounds the whole body.
    let agent: ureq::Agent = ureq::Agent::config_builder()
        .timeout_resolve(Some(Duration::from_secs(10)))
        .timeout_connect(Some(Duration::from_secs(10)))
        .timeout_send_request(Some(Duration::from_secs(10)))
        .timeout_recv_response(Some(Duration::from_secs(15)))
        .timeout_per_read(Some(stall))
        .http_status_as_error(false)
        .user_agent("Headstart")
        .build()
        .into();
    let mut answer = agent.get(url).call().map_err(|e| format!("getting {url} failed: {e}"))?;
    let header = |a: &ureq::http::Response<ureq::Body>, name: &str| a.headers().get(name).and_then(|v| v.to_str().ok()).unwrap_or_default().trim().to_string();
    let status = u32::from(answer.status().as_u16());
    let head = Head { status, content_type: header(&answer, "content-type") };
    if status != 200 {
        return Ok(head);
    }
    let length = match header(&answer, "content-length").as_str() {
        "" => None,
        text => Some(text.parse::<u64>().map_err(|_| format!("{host} gave a Content-Length of \"{text}\" for {path}"))?),
    };
    let etag = Some(header(&answer, "etag")).filter(|e| !e.is_empty() && !e.starts_with("W/"));
    let mut buf = vec![0u8; 1 << 16];
    let mut total = 0u64;
    let mut failures = 0;
    loop {
        let before = total;
        let mut reader = answer.body_mut().with_config().limit(u64::MAX).reader();
        let mut why = loop {
            match reader.read(&mut buf) {
                Ok(0) => match length {
                    Some(n) if n != total => break format!("{host} said its answer for {path} is {n} bytes and sent {total}"),
                    _ => return Ok(head),
                },
                Ok(read) => {
                    if total + read as u64 > limit {
                        return Err(format!("{host} sent more than {limit} bytes for {path}"));
                    }
                    total += read as u64;
                    sink(&buf[..read])?;
                }
                Err(e) => break format!("reading {host}'s answer failed: {e}"),
            }
        };
        drop(reader);
        let (Some(length), Some(etag)) = (length, &etag) else { return Err(why) };
        if total >= length {
            return Err(why);
        }
        if total > before {
            failures = 0;
        }
        answer = loop {
            failures += 1;
            if failures > RETRIES {
                return Err(why);
            }
            std::thread::sleep(pause * failures);
            match agent.get(url).header("Range", format!("bytes={total}-")).header("If-Range", etag).call() {
                Ok(a) => {
                    let rest = header(&a, "content-range") == format!("bytes {total}-{}/{length}", length - 1);
                    if a.status().as_u16() == 206 && rest && header(&a, "etag") == *etag {
                        break a;
                    }
                    // The whole file again, or another one: what the sink has cannot be taken back.
                    return Err(format!("{why}, and {host} would not send the rest (it answered {})", a.status().as_u16()));
                }
                Err(e) => why = format!("getting the rest of {url} failed: {e}"),
            }
        };
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::{BufRead, BufReader, Write};
    use std::net::{TcpListener, TcpStream};

    /// Answers one connection after another, handing each its request's text.
    fn serve(answers: Vec<Box<dyn FnOnce(String, TcpStream) + Send>>) -> String {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let url = format!("http://{}/f", listener.local_addr().unwrap());
        std::thread::spawn(move || {
            for answer in answers {
                let (stream, _) = listener.accept().unwrap();
                let mut request = String::new();
                let mut lines = BufReader::new(stream.try_clone().unwrap());
                while lines.read_line(&mut request).unwrap() > 2 {}
                answer(request.to_ascii_lowercase(), stream);
            }
        });
        url
    }

    fn fetch(url: &str, stall_ms: u64) -> Result<Vec<u8>, String> {
        let mut body = Vec::new();
        let mut sink = |c: &[u8]| {
            body.extend_from_slice(c);
            Ok(())
        };
        get_url(url, "h", "/f", 100, &mut sink, Duration::from_millis(stall_ms), Duration::from_millis(1))?;
        Ok(body)
    }

    #[test]
    fn a_download_slower_in_all_than_the_stall_timeout_still_finishes() {
        let url = serve(vec![Box::new(|_, mut s| {
            s.write_all(b"HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n").unwrap();
            for _ in 0..10 {
                std::thread::sleep(Duration::from_millis(100));
                s.write_all(b"x").unwrap();
            }
        })]);
        assert_eq!(fetch(&url, 500).unwrap(), b"xxxxxxxxxx");
    }

    #[test]
    fn a_dropped_download_goes_on_where_it_stopped() {
        let url = serve(vec![
            Box::new(|_, mut s| s.write_all(b"HTTP/1.1 200 OK\r\nETag: \"a\"\r\nContent-Length: 6\r\n\r\nabc").unwrap()),
            Box::new(|request, mut s| {
                assert!(request.contains("range: bytes=3-"), "{request}");
                s.write_all(b"HTTP/1.1 206 Partial Content\r\nETag: \"a\"\r\nContent-Range: bytes 3-5/6\r\nContent-Length: 3\r\n\r\ndef").unwrap();
            }),
        ]);
        assert_eq!(fetch(&url, 2000).unwrap(), b"abcdef");
    }

    #[test]
    fn a_file_that_changed_since_is_not_joined_to_the_part_had() {
        let url = serve(vec![
            Box::new(|_, mut s| s.write_all(b"HTTP/1.1 200 OK\r\nETag: \"a\"\r\nContent-Length: 6\r\n\r\nabc").unwrap()),
            Box::new(|_, mut s| s.write_all(b"HTTP/1.1 200 OK\r\nETag: \"b\"\r\nContent-Length: 6\r\n\r\nABCDEF").unwrap()),
        ]);
        assert!(fetch(&url, 2000).unwrap_err().contains("would not send the rest"));
    }
}
