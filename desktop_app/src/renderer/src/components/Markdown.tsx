import ReactMarkdown from 'react-markdown'
import remarkGfm from 'remark-gfm'

/**
 * Assistant replies are markdown: the model emits bold figures, bullet lists
 * and, for algorithm comparisons, GitHub-flavoured tables. Raw HTML is not
 * enabled, so model output cannot inject markup into the interface.
 */
export default function Markdown({ text }: { text: string }): React.JSX.Element {
  return (
    <div className="md">
      <ReactMarkdown
        remarkPlugins={[remarkGfm]}
        components={{
          // Tables are wider than the rail; let them scroll on their own rather
          // than forcing the panel to scroll sideways.
          table: ({ children }) => (
            <div className="md-table-wrap">
              <table>{children}</table>
            </div>
          ),
          a: ({ children, href }) => (
            <a href={href} target="_blank" rel="noreferrer">
              {children}
            </a>
          )
        }}
      >
        {text}
      </ReactMarkdown>
    </div>
  )
}
