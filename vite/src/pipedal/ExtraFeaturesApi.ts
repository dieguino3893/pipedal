export async function extraFetch<T>(url: string, body?: unknown): Promise<T> {
    const options: RequestInit = body === undefined ? {} : {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify(body),
    };
    const response = await fetch(url, options);
    let data: any = null;
    try {
        data = await response.json();
    } catch {
        throw new Error(`Invalid server response (${response.status})`);
    }
    if (!response.ok) {
        throw new Error(data?.error || `HTTP ${response.status}`);
    }
    return data as T;
}
