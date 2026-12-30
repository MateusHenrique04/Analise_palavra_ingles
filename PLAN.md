# Plano de Projeto: `corpus-analyzer` (C++20)

Analisador de Corpus e Vocabulário em linha de comando (CLI) feito em **C++20** para auxiliar no estudo de inglês. O programa recebe livros, artigos ou documentos nos formatos `.txt`, `.epub` ou `.pdf`, processa o texto e gera um relatório estruturado em **Markdown (`.md`)** com estatísticas, palavras novas priorizadas por frequência e frases de exemplo retiradas do próprio material.

---

## 1. Requisitos Funcionais

- **Entrada suportada:** arquivos `.txt`, `.epub` e `.pdf`.
- **Análise lexical:**
  - Contagem de total de palavras (*tokens*) e palavras únicas (*types*).
  - Remoção de pontuação mantendo contrações (`don't`, `it's`) e palavras hifenizadas quando fizer sentido.
  - Filtragem de *stop words* comuns (`the`, `and`, `of`, etc.).
  - Comparação com uma lista pessoal de palavras já conhecidas (`known_words.txt`) para calcular a **cobertura de vocabulário** (% do texto que você já domina).
- **Contexto real:** para cada palavra nova recomendada, capturar pelo menos 1 frase de exemplo original do texto.
- **Saída estruturada (`.md`):** relatório organizado com resumo, ranking de palavras para estudar e expressões frequentes.

---

## 2. Arquitetura Sugerida

```text
corpus-analyzer/
├── CMakeLists.txt
├── PLAN.md
├── data/
│   ├── stopwords_en.txt       # Lista de stop words em inglês
│   └── known_words.txt        # Palavras que você já domina (atualizável)
├── include/
│   ├── cli.hpp                # Parser de argumentos da linha de comando
│   ├── extractor.hpp          # Interface comum de extração de texto
│   ├── txt_extractor.hpp      # Leitor de .txt
│   ├── epub_extractor.hpp     # Leitor de .epub (ZIP + XHTML)
│   ├── pdf_extractor.hpp      # Leitor de .pdf
│   ├── analyzer.hpp           # Tokenização, contagem, filtros e frases
│   └── markdown_writer.hpp    # Gerador do relatório .md
├── src/
│   ├── main.cpp
│   ├── cli.cpp
│   ├── txt_extractor.cpp
│   ├── epub_extractor.cpp
│   ├── pdf_extractor.cpp
│   ├── analyzer.cpp
│   └── markdown_writer.cpp
└── tests/
    └── test_analyzer.cpp      # Testes unitários (Catch2 / GoogleTest)
```

---

## 3. Estratégia Técnica por Formato

| Formato | Como funciona por dentro | Estratégia recomendada em C++ |
| :--- | :--- | :--- |
| **`.txt`** | Texto puro (UTF-8) | Leitura direta com `std::ifstream`. |
| **`.epub`** | Arquivo `.zip` contendo capítulos em `.xhtml`/`.html` e `content.opf` | Usar **`miniz`** (fácil de incluir via `FetchContent` no CMake) para ler os arquivos `.xhtml` do ZIP + um limpador simples de tags HTML (ignorando `<script>` e `<style>`). |
| **`.pdf`** | Formato binário complexo com fontes, compressão e layout | **Opção A (Mais simples):** chamar `pdftotext` (Poppler) via processo externo.<br>**Opção B (Integrado):** linkar `poppler-cpp` via `vcpkg`. |

---

## 4. Exemplo de Saída (`.md` gerado pelo programa)

```markdown
# Relatório de Vocabulário: sample_book.epub

## Resumo
- **Total de palavras:** 42.310
- **Palavras únicas:** 4.890
- **Cobertura conhecida:** 84.2%
- **Palavras novas relevantes:** 185

## Top Palavras para Estudar
| # | Palavra | Frequência | Exemplo no texto |
| :--- | :--- | :---: | :--- |
| 1 | `reluctant` | 18 | *"He seemed reluctant to answer the question."* |
| 2 | `glimpse` | 14 | *"She caught a brief glimpse of the harbor."* |
```

---

## 5. Plano de Execução (Passo a Passo)

### Fase 0 — Preparação do Ambiente (Windows)
- [x] Instalar compilador C++20 (`g++` 16.2.0 via WinLibs), `cmake` e `ninja`.
- [x] Criar `CMakeLists.txt` inicial com padrão `C++20` e compilar um teste.

### Fase 1 — MVP com `.txt`
- [x] Implementar parser básico de CLI:
  - Ex: `corpus-analyzer input.txt -o estudo.md --top 50`
- [x] Implementar `TxtExtractor` para carregar arquivos `.txt`.
- [x] Implementar `Analyzer`:
  - Quebra do texto em sentenças e tokens (palavras).
  - Normalização para minúsculas e contagem com `std::unordered_map`.
- [x] Implementar `MarkdownWriter` para gerar o arquivo `.md` com estatísticas e tabela de frequência.

### Fase 2 — Recursos para Treinar Inglês
- [x] Carregar `data/stopwords_en.txt` e ignorar palavras funcionais comuns.
- [x] Carregar `data/known_words.txt` e calcular a % de cobertura lexical.
- [x] Armazenar a primeira frase completa onde cada palavra aparece para exibir como contexto.
- [x] Adicionar flag `--mark-known` para adicionar palavras aprendidas ao `known_words.txt`.

### Fase 3 — Suporte a `.epub`
- [x] Adicionar `miniz` ao `CMakeLists.txt` (via `FetchContent`).
- [x] Implementar `EpubExtractor`: abrir o `.epub` como ZIP, localizar arquivos `.html`/`.xhtml`, extrair o texto removendo tags e decodificar entidades HTML básicas.

### Fase 4 — Suporte a `.pdf`
- [x] Implementar `PdfExtractor` (via `pdftotext`).
- [x] Tratar hifenização de quebra de linha comum em PDFs (ex: `infor-\nmation` → `information`).

### Fase 5 — Qualidade, Testes e Extras
- [x] Configurar testes unitários (Catch2 via `FetchContent`) cobrindo tokenização, limpeza de HTML, de-hifenização de PDF e geração de saída.
- [x] (Extra) Lematização simples de sufixos em inglês (`-s`, `-ed`, `-ing`, `-ies`) via `--lemmatize`.
- [x] (Extra) Exportação opcional para CSV compatível com **Anki** (`--anki-csv`).
